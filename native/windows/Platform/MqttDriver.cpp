#include "MqttDriver.h"

#include "JsonCodec.h"

#include <winrt/Windows.Foundation.h>

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace telaviva {

namespace {

// The largest chunk passed to the core in one receive call. The core accepts up to 1 MiB.
constexpr std::size_t kMaxReceiveChunk = 65536;

std::string jsonBool(bool value)
{
    return value ? "true" : "false";
}

// One settings.sensors.server object, as the configure and browse_start events carry it.
std::string serverJson(const SensorServerSettings& server)
{
    return "{\"enabled\":" + jsonBool(server.enabled) + ",\"host\":" + jsonQuote(server.host) +
           ",\"port\":" + std::to_string(server.port) + ",\"username\":" + jsonQuote(server.username) +
           ",\"tls\":" + jsonBool(server.tls) + "}";
}

const char* kindName(SensorKind kind)
{
    return kind == SensorKind::Boolean ? "boolean" : "numeric";
}

// One sensor item. present and absent are written for boolean sensors only.
std::string itemJson(const SensorItem& item)
{
    std::string json = "{\"id\":" + jsonQuote(item.id) + ",\"name\":" + jsonQuote(item.name) +
                       ",\"kind\":" + jsonQuote(kindName(item.kind)) + ",\"topic\":" + jsonQuote(item.topic) +
                       ",\"field\":" + jsonQuote(item.field) +
                       ",\"availability_topic\":" + jsonQuote(item.availabilityTopic);
    if (item.kind == SensorKind::Boolean) {
        if (item.present) {
            json += ",\"present\":" + jsonQuote(*item.present);
        }
        if (item.absent) {
            json += ",\"absent\":" + jsonQuote(*item.absent);
        }
    }
    return json + "}";
}

// The configure event without its type and time: the part that decides whether a configuration changed.
std::string configureBody(const SensorServerSettings& server, const std::string& password,
                          const std::vector<SensorItem>& items)
{
    std::string itemsJson;
    for (const SensorItem& item : items) {
        if (!itemsJson.empty()) {
            itemsJson += ",";
        }
        itemsJson += itemJson(item);
    }
    return "\"server\":" + serverJson(server) + ",\"password\":" + jsonQuote(password) + ",\"items\":[" +
           itemsJson + "]}";
}

// {"type": type, "now_ms": now, ...members}, where members starts with a comma or is empty.
std::string eventWithNow(const char* type, uint64_t nowMs, const std::string& members = std::string())
{
    return std::string("{\"type\":\"") + type + "\",\"now_ms\":" + std::to_string(nowMs) + members + "}";
}

int hexValue(char digit)
{
    if (digit >= '0' && digit <= '9') {
        return digit - '0';
    }
    if (digit >= 'a' && digit <= 'f') {
        return digit - 'a' + 10;
    }
    if (digit >= 'A' && digit <= 'F') {
        return digit - 'A' + 10;
    }
    return -1;
}

// Two hex digits per byte. Returns nullopt for an odd length or a non-hex digit.
std::optional<std::vector<uint8_t>> decodeHex(const std::string& hex)
{
    if (hex.size() % 2 != 0) {
        return std::nullopt;
    }
    std::vector<uint8_t> bytes;
    bytes.reserve(hex.size() / 2);
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        const int high = hexValue(hex[i]);
        const int low = hexValue(hex[i + 1]);
        if (high < 0 || low < 0) {
            return std::nullopt;
        }
        bytes.push_back(static_cast<uint8_t>(high * 16 + low));
    }
    return bytes;
}

// Whole milliseconds from now until an absolute deadline; zero when it has passed.
std::chrono::milliseconds delayUntil(uint64_t deadlineMs, uint64_t nowMs)
{
    const uint64_t delay = deadlineMs > nowMs ? deadlineMs - nowMs : 0;
    return std::chrono::milliseconds(static_cast<long long>(delay));
}

}  // namespace

uint64_t UnbiasedInterruptClock::nowMs() const
{
    // QueryUnbiasedInterruptTime counts 100 ns units and, unlike the interrupt time, does not advance during sleep.
    ULONGLONG interruptTime = 0;
    QueryUnbiasedInterruptTime(&interruptTime);
    return static_cast<uint64_t>(interruptTime / 10000);
}

SerialExecutor::SerialExecutor() : thread_([this] { run(); }) {}

SerialExecutor::~SerialExecutor()
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_one();
    if (thread_.joinable()) {
        thread_.join();
    }
}

void SerialExecutor::post(std::function<void()> work)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        queue_.push_back(std::move(work));
    }
    wake_.notify_one();
}

void SerialExecutor::run()
{
    // The socket adapter is created on this thread, so it needs a COM apartment.
    try {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
    } catch (...) {
        // Already initialized in another mode: the socket adapter then reports its own failures.
    }
    for (;;) {
        std::function<void()> work;
        {
            std::unique_lock<std::mutex> lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
            if (queue_.empty()) {
                return;
            }
            work = std::move(queue_.front());
            queue_.pop_front();
        }
        try {
            work();
        } catch (...) {
            // Work is posted by the driver, which catches what it can; nothing may leave the thread.
        }
    }
}

MqttDriver::MqttDriver(IMqttApi& api, IMqttTransport& transport, IMqttExecutor& executor, IScheduler& scheduler,
                       IMqttClock& clock, MqttCommandSink submit)
    : api_(api), transport_(transport), executor_(executor), scheduler_(scheduler), clock_(clock),
      submit_(std::move(submit))
{
    transport_.setSink(this);
}

MqttDriver::~MqttDriver()
{
    shutdown();
    // setSink waits for any transport callback in progress, so none reaches this object afterwards.
    transport_.setSink(nullptr);
}

void MqttDriver::configure(const SensorServerSettings& server, const std::string& password,
                           const std::vector<SensorItem>& items)
{
    std::string body = configureBody(server, password, items);
    executor_.post([this, body = std::move(body)] {
        std::lock_guard<std::recursive_mutex> lock(run_);
        if (stopped_ || (lastConfigure_ && *lastConfigure_ == body)) {
            return;
        }
        lastConfigure_ = body;
        dispatch("{\"type\":\"configure\",\"now_ms\":" + std::to_string(clock_.nowMs()) + "," + body);
    });
}

void MqttDriver::browseStart(const SensorServerSettings& server, const std::string& password)
{
    executor_.post([this, server, password] {
        std::lock_guard<std::recursive_mutex> lock(run_);
        if (stopped_) {
            return;
        }
        dispatch(eventWithNow("browse_start", clock_.nowMs(),
                              ",\"server\":" + serverJson(server) + ",\"password\":" + jsonQuote(password)));
    });
}

void MqttDriver::browseStop()
{
    executor_.post([this] {
        std::lock_guard<std::recursive_mutex> lock(run_);
        if (stopped_) {
            return;
        }
        dispatch(eventWithNow("browse_stop", clock_.nowMs()));
    });
}

void MqttDriver::browseList(MqttBrowseCallback callback)
{
    executor_.post([this, callback = std::move(callback)] {
        std::lock_guard<std::recursive_mutex> lock(run_);
        if (stopped_) {
            return;
        }
        const std::optional<MqttStepResult> result = dispatch(eventWithNow("browse_list", clock_.nowMs()));
        if (result && callback) {
            callback(result->browse.value_or(MqttBrowseSnapshot{}));
        }
    });
}

void MqttDriver::suspend()
{
    executor_.post([this] {
        std::lock_guard<std::recursive_mutex> lock(run_);
        if (stopped_) {
            return;
        }
        dispatch(eventWithNow("suspend", clock_.nowMs()));
    });
}

void MqttDriver::resume()
{
    executor_.post([this] {
        std::lock_guard<std::recursive_mutex> lock(run_);
        if (stopped_) {
            return;
        }
        dispatch(eventWithNow("resume", clock_.nowMs()));
    });
}

void MqttDriver::setSensorTick(std::optional<int64_t> afterMs)
{
    executor_.post([this, afterMs] {
        std::lock_guard<std::recursive_mutex> lock(run_);
        if (stopped_) {
            return;
        }
        if (!afterMs) {
            cancelSensorTimer();
            return;
        }
        const std::chrono::milliseconds delay(std::max<int64_t>(0, *afterMs));
        const uint64_t dueMs = clock_.nowMs() + static_cast<uint64_t>(delay.count());
        // A pending tick due no later than this request already covers it. Snapshots arrive often, and
        // replacing the timer on each one could postpone the tick for ever.
        if (sensorArmed_ && sensorDueMs_ <= dueMs) {
            return;
        }
        cancelSensorTimer();
        const uint64_t epoch = sensorEpoch_;
        sensorTimer_ = scheduler_.scheduleOnce(delay, toleranceFor(delay), [this, epoch] {
            executor_.post([this, epoch] { onSensorTimer(epoch); });
        });
        sensorArmed_ = true;
        sensorDueMs_ = dueMs;
    });
}

uint64_t MqttDriver::nowMs() const
{
    return clock_.nowMs();
}

void MqttDriver::shutdown()
{
    std::lock_guard<std::recursive_mutex> lock(run_);
    if (stopped_) {
        return;
    }
    cancelCoreTimer();
    cancelSensorTimer();

    // The core is asked to close its sessions. Only the close effects of these replies run.
    closing_ = true;
    const uint64_t now = clock_.nowMs();
    dispatch(eventWithNow("browse_stop", now));
    dispatch("{\"type\":\"configure\",\"now_ms\":" + std::to_string(now) + "," +
             configureBody(SensorServerSettings{}, std::string(), std::vector<SensorItem>{}));
    closing_ = false;

    stopped_ = true;
    // Copied first: a transport that reports during close must not change the set being walked.
    const std::set<uint64_t> open = std::move(live_);
    live_.clear();
    for (const uint64_t connection : open) {
        transport_.close(connection);
    }
}

void MqttDriver::onOpened(uint64_t connection)
{
    executor_.post([this, connection] {
        std::lock_guard<std::recursive_mutex> lock(run_);
        if (stopped_ || live_.count(connection) == 0) {
            return;
        }
        dispatch(eventWithNow("opened", clock_.nowMs(), ",\"connection\":" + std::to_string(connection)));
    });
}

void MqttDriver::onReceived(uint64_t connection, std::vector<uint8_t> bytes)
{
    executor_.post([this, connection, bytes = std::move(bytes)] {
        std::lock_guard<std::recursive_mutex> lock(run_);
        for (std::size_t offset = 0; offset < bytes.size(); offset += kMaxReceiveChunk) {
            // A reply may close the connection, so the check runs for every chunk.
            if (stopped_ || live_.count(connection) == 0) {
                return;
            }
            const std::size_t count = std::min(kMaxReceiveChunk, bytes.size() - offset);
            const std::vector<uint8_t> chunk(bytes.begin() + static_cast<std::ptrdiff_t>(offset),
                                             bytes.begin() + static_cast<std::ptrdiff_t>(offset + count));
            apply(api_.receive(connection, clock_.nowMs(), chunk));
        }
    });
}

void MqttDriver::onClosed(uint64_t connection, std::optional<std::string> error)
{
    executor_.post([this, connection, error = std::move(error)] {
        std::lock_guard<std::recursive_mutex> lock(run_);
        if (stopped_ || live_.count(connection) == 0) {
            return;
        }
        // Forgotten before the core hears of it, so a later event for this connection is stale.
        live_.erase(connection);
        const std::string errorJson = error ? jsonQuote(*error) : std::string("null");
        dispatch(eventWithNow("closed", clock_.nowMs(),
                              ",\"connection\":" + std::to_string(connection) + ",\"error\":" + errorJson));
    });
}

std::optional<MqttStepResult> MqttDriver::dispatch(const std::string& eventJson)
{
    return apply(api_.step(eventJson));
}

std::optional<MqttStepResult> MqttDriver::apply(const std::string& replyJson)
{
    if (replyJson.empty()) {
        return std::nullopt;
    }
    MqttStepResult result;
    try {
        result = parseMqttStepResult(replyJson);
    } catch (const std::exception&) {
        // A reply the driver cannot read changes nothing.
        return std::nullopt;
    }
    // The deadline is armed before the effects run, so a nested event (a synchronous transport) can
    // arm a later one without this reply's older deadline overriding it.
    if (!closing_) {
        applyDeadline(result.nextDeadlineMs);
    }
    execute(result.effects);
    return result;
}

void MqttDriver::execute(const std::vector<MqttEffect>& effects)
{
    for (const MqttEffect& effect : effects) {
        if (closing_ && effect.type != MqttEffectType::Close) {
            continue;
        }
        switch (effect.type) {
        case MqttEffectType::Open:
            live_.insert(effect.connection);
            transport_.open(effect.connection, effect.host, effect.port, effect.tls);
            break;
        case MqttEffectType::Send: {
            if (live_.count(effect.connection) == 0) {
                break;
            }
            const std::optional<std::vector<uint8_t>> bytes = decodeHex(effect.hex);
            if (bytes) {
                transport_.send(effect.connection, *bytes);
            }
            break;
        }
        case MqttEffectType::Close:
            live_.erase(effect.connection);
            transport_.close(effect.connection);
            break;
        case MqttEffectType::SubmitCommand:
            submit_(effect.commandJson);
            break;
        }
    }
}

void MqttDriver::applyDeadline(std::optional<uint64_t> deadlineMs)
{
    if (!deadlineMs) {
        cancelCoreTimer();
        return;
    }
    if (coreArmed_ && coreDeadlineMs_ == *deadlineMs) {
        return;
    }
    cancelCoreTimer();
    const uint64_t epoch = coreEpoch_;
    const std::chrono::milliseconds delay = delayUntil(*deadlineMs, clock_.nowMs());
    coreTimer_ = scheduler_.scheduleOnce(delay, toleranceFor(delay), [this, epoch] {
        executor_.post([this, epoch] { onCoreTimer(epoch); });
    });
    coreArmed_ = true;
    coreDeadlineMs_ = *deadlineMs;
}

void MqttDriver::cancelCoreTimer()
{
    if (coreArmed_) {
        scheduler_.cancel(coreTimer_);
    }
    coreArmed_ = false;
    coreTimer_ = kInvalidTimerId;
    // Any callback already queued for the old timer is now stale.
    ++coreEpoch_;
}

void MqttDriver::cancelSensorTimer()
{
    if (sensorArmed_) {
        scheduler_.cancel(sensorTimer_);
    }
    sensorArmed_ = false;
    sensorTimer_ = kInvalidTimerId;
    sensorDueMs_ = 0;
    // Any callback already queued for the old timer is now stale.
    ++sensorEpoch_;
}

void MqttDriver::onCoreTimer(uint64_t epoch)
{
    std::lock_guard<std::recursive_mutex> lock(run_);
    if (stopped_ || epoch != coreEpoch_) {
        return;
    }
    // Cleared first, so the tick's reply may arm the next deadline.
    coreArmed_ = false;
    coreTimer_ = kInvalidTimerId;
    dispatch(eventWithNow("tick", clock_.nowMs()));
}

void MqttDriver::onSensorTimer(uint64_t epoch)
{
    std::lock_guard<std::recursive_mutex> lock(run_);
    if (stopped_ || epoch != sensorEpoch_) {
        return;
    }
    sensorArmed_ = false;
    sensorTimer_ = kInvalidTimerId;
    submit_("{\"type\":\"sensor_tick\",\"at_ms\":" + std::to_string(clock_.nowMs()) + "}");
}

}  // namespace telaviva
