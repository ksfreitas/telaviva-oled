#pragma once
// The app's Home Assistant sensor service: the stored access token with an in-memory copy, the Home Assistant session
// (core handle, WebSocket adapter, executor and driver) and the rule for when that session runs. The snapshot thread
// calls publish(); the UI thread calls the token, browse and power methods; shutdown calls stop(). Its mutex guards the
// session pointer, the cache and the last configuration. Nothing waits on the executor while the mutex is held: the
// driver's shutdown does, and it runs only after the mutex is released.
#include "Platform/HaDriver.h"
#include "Platform/SensorSettings.h"
#include "Platform/SensorTokenStore.h"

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

    // UI thread. Whether the store holds a token for one normalized address, or cannot read the entry it holds.
    SensorTokenStatus tokenStatus(const std::string& url);
    // Stores the token for one address and applies it to the session. False when the store refuses it or it is empty.
    bool saveToken(const std::string& url, const std::string& token);
    // UI thread. Erases the stored token that the change from previous to updated leaves unused (tokenToErase),
    // and applies the change to the session.
    void serverChanged(const SensorServerSettings& previous, const SensorServerSettings& updated);

    // UI thread. Opens the browse session, which is also the connection test. The token typed by the user is used;
    // when it is empty, the stored token of the address is.
    void browseStart(const std::string& url, const std::string& typedToken);
    void browseStop();
    // Asks for the entity list. The callback runs on the executor thread.
    void browseList(HaBrowseCallback callback);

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
    // The stored token for one address, cached in memory. Caller holds mutex_.
    SensorTokenRead tokenLocked(const std::string& url);

    struct CachedToken {
        std::string url;
        SensorTokenRead read;
    };

    telaviva::UnbiasedInterruptClock clock_;
    IScheduler& scheduler_;
    std::function<void(const std::string& commandJson)> submit_;
    SensorTokenStore tokens_;

    std::mutex mutex_;
    bool accepting_ = true;
    std::unique_ptr<SensorSession> session_;
    std::optional<SensorSettings> last_;
    std::optional<uint64_t> lastTick_;
    std::optional<CachedToken> cache_;
};

}  // namespace telaviva::host
