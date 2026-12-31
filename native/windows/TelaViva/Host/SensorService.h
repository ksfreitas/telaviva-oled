#pragma once
// The app's MQTT sensor service: the stored server password with an in-memory copy, the MQTT session (core
// handle, socket adapter, executor and driver) and the rule for when that session runs. The snapshot thread calls
// publish(); the UI thread calls the password, browse and power methods; shutdown calls stop(). Its mutex guards the
// session pointer, the cache and the last configuration. Nothing waits on the executor while the mutex is held:
// the driver's shutdown does, and it runs only after the mutex is released.
#include "Platform/MqttDriver.h"
#include "Platform/SensorPasswordStore.h"
#include "Platform/SensorSettings.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>

namespace telaviva::host {

class SensorSession;

class SensorService final {
public:
    // scheduler runs the sensor tick timer. submit sends one core command (sensor_tick) from the executor thread.
    SensorService(IScheduler& scheduler, std::function<void(const std::string& commandJson)> submit);
    // Calls stop().
    ~SensorService();

    SensorService(const SensorService&) = delete;
    SensorService& operator=(const SensorService&) = delete;

    // Snapshot thread. Applies the configuration of a snapshot and its next sensor tick. The session is created the
    // first time the settings differ from the default, so a user who never turned the feature on gets no socket,
    // no thread and no timer.
    void publish(const SensorSettings& sensors, std::optional<uint64_t> nextTickInMs);

    // UI thread. Whether the store holds a password for one server, or cannot read the entry it holds.
    telaviva::SensorPasswordStatus passwordStatus(const std::string& host, uint16_t port);
    // Stores the password for one server and applies it to the session. False when the store refuses it or it is empty.
    bool savePassword(const std::string& host, uint16_t port, const std::string& password);
    // UI thread. Erases the stored passwords that the change from previous to updated leaves unused (passwordKeysToErase),
    // and applies the change to the session. Nothing happens when no password is erased.
    void serverChanged(const telaviva::SensorServerSettings& previous, const telaviva::SensorServerSettings& updated);

    // UI thread. Opens the browse session, which is also the connection test, with the stored password.
    void browseStart(const SensorServerSettings& server);
    void browseStop();
    // Asks for the topic list. The callback runs on the executor thread.
    void browseList(MqttBrowseCallback callback);

    // UI thread, from the power events.
    void suspend();
    void resume();

    // The clock the session stamps its events with. Safe from any thread.
    uint64_t nowMs();

    // Closes every connection and stops the session. Idempotent; afterwards every call does nothing.
    void stop();

private:
    // Creates the session if it does not exist. Caller holds mutex_.
    SensorSession& ensureSessionLocked();
    // Applies last_ and lastTick_ to the session. Caller holds mutex_.
    void configureLocked();
    // The stored password for one server, cached in memory. Caller holds mutex_.
    telaviva::SensorPasswordRead passwordLocked(const std::string& host, uint16_t port);

    struct CachedPassword {
        std::string key;  // "host:port"
        telaviva::SensorPasswordRead read;
    };

    telaviva::UnbiasedInterruptClock clock_;
    IScheduler& scheduler_;
    std::function<void(const std::string& commandJson)> submit_;
    SensorPasswordStore passwords_;

    std::mutex mutex_;
    bool accepting_ = true;
    std::unique_ptr<SensorSession> session_;
    std::optional<SensorSettings> last_;
    std::optional<uint64_t> lastTick_;
    std::optional<CachedPassword> cache_;
};

}  // namespace telaviva::host
