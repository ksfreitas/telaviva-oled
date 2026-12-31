#include "pch.h"
#include "Host/SensorService.h"

#include "Platform/JsonCodec.h"
#include "Platform/MqttApi.h"
#include "Platform/StreamSocketTransport.h"

#include <utility>

namespace telaviva::host {

namespace {

// True when the sensor settings are the core's defaults, which the core also writes as absent.
bool isDefaultSensors(const SensorSettings& sensors)
{
    return buildSensorSettingsJson(sensors) == buildSensorSettingsJson(SensorSettings{});
}

std::string passwordKey(const std::string& host, uint16_t port)
{
    return host + ":" + std::to_string(port);
}

}  // namespace

// The parts of one MQTT session, built together. Destroying it follows the order MqttDriver.h requires, so the
// driver's destructor always finds the transport alive and no event reaches a destroyed object.
class SensorSession final {
public:
    SensorSession(IScheduler& scheduler, IMqttClock& clock, MqttCommandSink submit)
        : api_(std::make_unique<CoreMqttApi>()),
          transport_(std::make_unique<StreamSocketTransport>()),
          executor_(std::make_unique<SerialExecutor>()),
          driver_(std::make_unique<MqttDriver>(*api_, *transport_, *executor_, scheduler, clock, std::move(submit)))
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

    MqttDriver& driver() { return *driver_; }

private:
    std::unique_ptr<CoreMqttApi> api_;
    std::unique_ptr<StreamSocketTransport> transport_;
    std::unique_ptr<SerialExecutor> executor_;
    std::unique_ptr<MqttDriver> driver_;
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

telaviva::SensorPasswordStatus SensorService::passwordStatus(const std::string& host, uint16_t port)
{
    std::lock_guard<std::mutex> lock(mutex_);
    return passwordLocked(host, port).status;
}

bool SensorService::savePassword(const std::string& host, uint16_t port, const std::string& password)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!accepting_ || password.empty() || !passwords_.save(host, port, password)) {
        return false;
    }
    cache_ = CachedPassword{ passwordKey(host, port),
                             telaviva::SensorPasswordRead{ telaviva::SensorPasswordStatus::Present, password } };
    configureLocked();
    return true;
}

void SensorService::serverChanged(const telaviva::SensorServerSettings& previous, const telaviva::SensorServerSettings& updated)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!accepting_) {
        return;
    }
    const std::vector<telaviva::SensorPasswordKey> keys = telaviva::passwordKeysToErase(previous, updated);
    if (keys.empty()) {
        return;
    }
    for (const telaviva::SensorPasswordKey& key : keys) {
        passwords_.erase(key.host, key.port);
        if (cache_ && cache_->key == passwordKey(key.host, key.port)) {
            cache_.reset();
        }
    }
    configureLocked();
}

void SensorService::browseStart(const SensorServerSettings& server)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!accepting_) {
        return;
    }
    // The user asked for the connection test, so the session is created here if the snapshot has not yet.
    const std::string password = passwordLocked(server.host, server.port).password;
    ensureSessionLocked().driver().browseStart(server, password);
}

void SensorService::browseStop()
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (session_) {
        session_->driver().browseStop();
    }
}

void SensorService::browseList(MqttBrowseCallback callback)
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
    // A disabled server gets no password: the driver is configured only to disconnect.
    const std::string password = server.enabled ? passwordLocked(server.host, server.port).password : std::string();
    MqttDriver& driver = session_->driver();
    driver.configure(server, password, last_->items);
    driver.setSensorTick(lastTick_ ? std::optional<int64_t>(static_cast<int64_t>(*lastTick_)) : std::nullopt);
}

telaviva::SensorPasswordRead SensorService::passwordLocked(const std::string& host, uint16_t port)
{
    const std::string key = passwordKey(host, port);
    if (!cache_ || cache_->key != key) {
        cache_ = CachedPassword{ key, passwords_.load(host, port) };
    }
    return cache_->read;
}

}  // namespace telaviva::host
