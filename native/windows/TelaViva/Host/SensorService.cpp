#include "pch.h"
#include "Host/SensorService.h"

#include "Platform/HaApi.h"
#include "Platform/JsonCodec.h"
#include "Platform/WebSocketTransport.h"

#include <utility>

namespace telaviva::host {

namespace {

// True when the sensor settings are the core's defaults, which the core also writes as absent.
bool isDefaultSensors(const SensorSettings& sensors)
{
    return buildSensorSettingsJson(sensors) == buildSensorSettingsJson(SensorSettings{});
}

}  // namespace

// The parts of one Home Assistant session, built together. Destroying it follows the order HaDriver.h requires, so the
// driver's destructor always finds the transport alive and no event reaches a destroyed object.
class SensorSession final {
public:
    SensorSession(IScheduler& scheduler, IHaClock& clock, HaCommandSink submit)
        : api_(std::make_unique<CoreHaApi>()),
          transport_(std::make_unique<WebSocketTransport>()),
          executor_(std::make_unique<SerialExecutor>()),
          driver_(std::make_unique<HaDriver>(*api_, *transport_, *executor_, scheduler, clock, std::move(submit)))
    {
    }

    ~SensorSession()
    {
        // Connections close and the timers stop first. Then the transport stops delivering events, and the executor
        // runs its queued work, which does nothing now, before it is joined. The driver goes after the executor
        // (its queued work uses the driver) and before the transport (its destructor calls setSink).
        driver_->shutdown();
        transport_->setSink(nullptr);
        executor_.reset();
        driver_.reset();
        transport_.reset();
        api_.reset();
    }

    SensorSession(const SensorSession&) = delete;
    SensorSession& operator=(const SensorSession&) = delete;

    HaDriver& driver() { return *driver_; }

private:
    std::unique_ptr<CoreHaApi> api_;
    std::unique_ptr<WebSocketTransport> transport_;
    std::unique_ptr<SerialExecutor> executor_;
    std::unique_ptr<HaDriver> driver_;
};

SensorService::SensorService(IScheduler& scheduler, std::function<void(const std::string& commandJson)> submit)
    : scheduler_(scheduler), submit_(std::move(submit))
{
}

SensorService::~SensorService()
{
    stop();
}

void SensorService::publish(const SensorSettings& sensors, std::optional<uint64_t> nextTickInMs)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!accepting_) {
        return;
    }
    if (!session_ && isDefaultSensors(sensors)) {
        return;
    }
    last_ = sensors;
    lastTick_ = nextTickInMs;
    ensureSessionLocked();
    configureLocked();
}

SensorTokenStatus SensorService::tokenStatus(const std::string& url)
{
    std::lock_guard<std::mutex> lock(mutex_);
    return tokenLocked(url).status;
}

bool SensorService::saveToken(const std::string& url, const std::string& token)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!accepting_ || token.empty() || !tokens_.save(url, token)) {
        return false;
    }
    cache_ = CachedToken{ url, SensorTokenRead{ SensorTokenStatus::Present, token } };
    configureLocked();
    return true;
}

void SensorService::serverChanged(const SensorServerSettings& previous, const SensorServerSettings& updated)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!accepting_) {
        return;
    }
    // Only the stored token goes here: the next snapshot carries the new configuration to the session.
    const std::optional<std::string> url = tokenToErase(previous, updated);
    if (url) {
        tokens_.erase(*url);
        if (cache_ && cache_->url == *url) {
            cache_.reset();
        }
    }
}

void SensorService::browseStart(const std::string& url, const std::string& typedToken)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!accepting_) {
        return;
    }
    // The user asked for the connection test, so the session is created here if the snapshot has not yet.
    const std::string token = typedToken.empty() ? tokenLocked(url).token : typedToken;
    ensureSessionLocked().driver().browseStart(url, token);
}

void SensorService::browseStop()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (session_) {
        session_->driver().browseStop();
    }
}

void SensorService::browseList(HaBrowseCallback callback)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (session_) {
        session_->driver().browseList(std::move(callback));
    }
}

void SensorService::suspend()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (session_) {
        session_->driver().suspend();
    }
}

void SensorService::resume()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (session_) {
        session_->driver().resume();
    }
}

uint64_t SensorService::nowMs()
{
    return clock_.nowMs();
}

void SensorService::stop()
{
    std::unique_ptr<SensorSession> session;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        accepting_ = false;
        session = std::move(session_);
        last_.reset();
        lastTick_.reset();
        cache_.reset();
    }
    // Closed outside the mutex, as the driver's shutdown waits for executor work that may need the snapshot thread.
    session.reset();
}

SensorSession& SensorService::ensureSessionLocked()
{
    if (!session_) {
        session_ = std::make_unique<SensorSession>(scheduler_, clock_, submit_);
    }
    return *session_;
}

void SensorService::configureLocked()
{
    if (!session_ || !last_) {
        return;
    }
    const SensorServerSettings& server = last_->server;
    // A disabled server gets no token: the driver is configured only to disconnect.
    const std::string token = server.enabled ? tokenLocked(server.url).token : std::string();
    HaDriver& driver = session_->driver();
    driver.configure(server, token, last_->items);
    driver.setSensorTick(lastTick_ ? std::optional<int64_t>(static_cast<int64_t>(*lastTick_)) : std::nullopt);
}

SensorTokenRead SensorService::tokenLocked(const std::string& url)
{
    if (!cache_ || cache_->url != url) {
        cache_ = CachedToken{ url, tokens_.load(url) };
    }
    return cache_->read;
}

}  // namespace telaviva::host
