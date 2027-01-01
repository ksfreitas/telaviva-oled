#include "HaDriver.h"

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

std::string jsonBool(bool value)
{
    return value ? "true" : "false";
}

// One settings.sensors.server object, as the configure and browse_start events carry it.
std::string serverJson(const SensorServerSettings& server)
{
    return "{\"enabled\":" + jsonBool(server.enabled) + ",\"url\":" + jsonQuote(server.url) + "}";
}

const char* kindName(SensorKind kind)
{
    return kind == SensorKind::Boolean ? "boolean" : "numeric";
}

// One sensor item: its id, name, kind and entity ID. The core rejects any other member.
std::string itemJson(const SensorItem& item)
{
    return "{\"id\":" + jsonQuote(item.id) + ",\"name\":" + jsonQuote(item.name) +
           ",\"kind\":" + jsonQuote(kindName(item.kind)) + ",\"entity_id\":" + jsonQuote(item.entityId) + "}";
}

// The configure event without its type and time: the part that decides whether a configuration changed.
std::string configureBody(const SensorServerSettings& server, const std::string& token,
                          const std::vector<SensorItem>& items)
{
    std::string itemsJson;
    for (const SensorItem& item : items) {
        if (!itemsJson.empty()) {
            itemsJson += ",";
        }
        itemsJson += itemJson(item);
    }
    return "\"server\":" + serverJson(server) + ",\"token\":" + jsonQuote(token) + ",\"items\":[" + itemsJson + "]}";
}

// {"type": type, "now_ms": now, ...members}, where members starts with a comma or is empty.
std::string eventWithNow(const char* type, uint64_t nowMs, const std::string& members = std::string())
{
    return std::string("{\"type\":\"") + type + "\",\"now_ms\":" + std::to_string(nowMs) + members + "}";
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

HaDriver::HaDriver(IHaApi& api, IHaTransport& transport, IHaExecutor& executor, IScheduler& scheduler,
                   IHaClock& clock, HaCommandSink submit)
    : api_(api), transport_(transport), executor_(executor), scheduler_(scheduler), clock_(clock),
      submit_(std::move(submit))
{
    transport_.setSink(this);
}

HaDriver::~HaDriver()
{
    shutdown();
    // setSink waits for any transport callback in progress, so none reaches this object afterwards.
    transport_.setSink(nullptr);
}

void HaDriver::configure(const SensorServerSettings& server, const std::string& token,
                         const std::vector<SensorItem>& items)
{
    std::string body = configureBody(server, token, items);
    executor_.post([this, body = std::move(body)] {
        std::lock_guard<std::recursive_mutex> lock(run_);
        if (stopped_ || (lastConfigure_ && *lastConfigure_ == body)) {
            return;
        }
        lastConfigure_ = body;
        dispatch("{\"type\":\"configure\",\"now_ms\":" + std::to_string(clock_.nowMs()) + "," + body);
    });
}

void HaDriver::browseStart(const std::string& url, const std::string& token)
{
    executor_.post([this, url, token] {
        std::lock_guard<std::recursive_mutex> lock(run_);
        if (stopped_) {
            return;
        }
        dispatch(eventWithNow("browse_start", clock_.nowMs(),
                              ",\"url\":" + jsonQuote(url) + ",\"token\":" + jsonQuote(token)));
    });
}

void HaDriver::browseStop()
{
    executor_.post([this] {
        std::lock_guard<std::recursive_mutex> lock(run_);
        if (stopped_) {
            return;
        }
        dispatch(eventWithNow("browse_stop", clock_.nowMs()));
    });
}

void HaDriver::browseList(HaBrowseCallback callback)
{
    executor_.post([this, callback = std::move(callback)] {
        std::lock_guard<std::recursive_mutex> lock(run_);
        if (stopped_) {
            return;
        }
        const std::optional<HaStepResult> result = dispatch(eventWithNow("browse_list", clock_.nowMs()));
        if (result && callback) {
            callback(result->browse.value_or(HaBrowseSnapshot{}));
        }
    });
}

void HaDriver::suspend()
{
    executor_.post([this] {
        std::lock_guard<std::recursive_mutex> lock(run_);
        if (stopped_) {
            return;
        }
        dispatch(eventWithNow("suspend", clock_.nowMs()));
    });
}

void HaDriver::resume()
{
    executor_.post([this] {
        std::lock_guard<std::recursive_mutex> lock(run_);
        if (stopped_) {
            return;
        }
        dispatch(eventWithNow("resume", clock_.nowMs()));
    });
}

void HaDriver::setSensorTick(std::optional<int64_t> afterMs)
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

uint64_t HaDriver::nowMs() const
{
    return clock_.nowMs();
}

void HaDriver::shutdown()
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

void HaDriver::onOpened(uint64_t connection)
{
    executor_.post([this, connection] {
        std::lock_guard<std::recursive_mutex> lock(run_);
        if (stopped_ || live_.count(connection) == 0) {
            return;
        }
        dispatch(eventWithNow("opened", clock_.nowMs(), ",\"connection\":" + std::to_string(connection)));
    });
}

void HaDriver::onReceived(uint64_t connection, std::string text)
{
    executor_.post([this, connection, text = std::move(text)] {
        std::lock_guard<std::recursive_mutex> lock(run_);
        if (stopped_ || live_.count(connection) == 0) {
            return;
        }
        const HaReceiveReply reply = api_.receive(connection, clock_.nowMs(), text);
        if (reply.tooLarge) {
            // The core refuses a message over its limit: the socket is closed and reported as closed.
            live_.erase(connection);
            transport_.close(connection);
            dispatch(eventWithNow("closed", clock_.nowMs(),
                                  ",\"connection\":" + std::to_string(connection) + ",\"error\":\"closed\""));
            return;
        }
        apply(reply.json);
    });
}

void HaDriver::onClosed(uint64_t connection, std::optional<std::string> error)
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

std::optional<HaStepResult> HaDriver::dispatch(const std::string& eventJson)
{
    return apply(api_.step(eventJson));
}

std::optional<HaStepResult> HaDriver::apply(const std::string& replyJson)
{
    if (replyJson.empty()) {
        return std::nullopt;
    }
    HaStepResult result;
    try {
        result = parseHaStepResult(replyJson);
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

void HaDriver::execute(const std::vector<HaEffect>& effects)
{
    for (const HaEffect& effect : effects) {
        if (closing_ && effect.type != HaEffectType::Close) {
            continue;
        }
        switch (effect.type) {
        case HaEffectType::Open:
            live_.insert(effect.connection);
            transport_.open(effect.connection, effect.url);
            break;
        case HaEffectType::Send:
            if (live_.count(effect.connection) != 0) {
                transport_.send(effect.connection, effect.text);
            }
            break;
        case HaEffectType::Close:
            live_.erase(effect.connection);
            transport_.close(effect.connection);
            break;
        case HaEffectType::SubmitCommand:
            submit_(effect.commandJson);
            break;
        }
    }
}

void HaDriver::applyDeadline(std::optional<uint64_t> deadlineMs)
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

void HaDriver::cancelCoreTimer()
{
    if (coreArmed_) {
        scheduler_.cancel(coreTimer_);
    }
    coreArmed_ = false;
    coreTimer_ = kInvalidTimerId;
    // Any callback already queued for the old timer is now stale.
    ++coreEpoch_;
}

void HaDriver::cancelSensorTimer()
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

void HaDriver::onCoreTimer(uint64_t epoch)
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

void HaDriver::onSensorTimer(uint64_t epoch)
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
