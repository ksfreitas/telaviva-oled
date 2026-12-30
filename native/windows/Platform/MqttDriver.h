#pragma once
// MQTT adapter over the core's MQTT handle (tv_mqtt_*, architecture Decisions 1 and 3). It turns
// configuration, browse, power, socket and timer calls into events, runs the returned effects in
// order, and owns the two timers: the core's next deadline and the sensor_tick. It holds no
// protocol or presence policy of its own. Everything runs on one serial executor. No windows.h here.
#include "IMqttTransport.h"
#include "MqttApi.h"
#include "Scheduler.h"
#include "SensorSettings.h"

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <vector>

namespace telaviva {

// Monotonic milliseconds that do not advance while the computer sleeps.
struct IMqttClock {
    virtual ~IMqttClock() = default;
    virtual uint64_t nowMs() const = 0;
};

// QueryUnbiasedInterruptTime, in milliseconds: it stops during sleep, so a night's sleep is not an outage.
class UnbiasedInterruptClock final : public IMqttClock {
public:
    uint64_t nowMs() const override;
};

// Runs posted work in the order it was posted.
struct IMqttExecutor {
    virtual ~IMqttExecutor() = default;
    virtual void post(std::function<void()> work) = 0;
};

// One worker thread that runs posted work in FIFO order. The thread joins COM as a multithreaded
// apartment, because the socket adapter is created on it. The destructor runs the queued work, then joins.
class SerialExecutor final : public IMqttExecutor {
public:
    SerialExecutor();
    ~SerialExecutor() override;

    SerialExecutor(const SerialExecutor&) = delete;
    SerialExecutor& operator=(const SerialExecutor&) = delete;

    void post(std::function<void()> work) override;

private:
    void run();

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::function<void()>> queue_;
    bool stopping_ = false;
    std::thread thread_;
};

// Sends one core command as it is (tv_submit). Used for sensor_tick. Called on the executor.
using MqttCommandSink = std::function<void(const std::string& commandJson)>;

// Receives the browse snapshot from browseList. Called on the executor.
using MqttBrowseCallback = std::function<void(const MqttBrowseSnapshot& snapshot)>;

// Drives the MQTT handle. The driver holds references only, so every argument must outlive it.
//
// Destruction order: destroy the transport first (its destructor delivers no event after it returns),
// then the executor (a SerialExecutor runs its queued work before it joins), then the driver. The
// driver's destructor calls shutdown().
class MqttDriver final : public IMqttTransportSink {
public:
    MqttDriver(IMqttApi& api, IMqttTransport& transport, IMqttExecutor& executor, IScheduler& scheduler,
               IMqttClock& clock, MqttCommandSink submit);
    ~MqttDriver() override;

    MqttDriver(const MqttDriver&) = delete;
    MqttDriver& operator=(const MqttDriver&) = delete;

    // The main session. Sends the configure event only when the server, the password or the items
    // differ from the last configuration sent. server.enabled false stops the session.
    void configure(const SensorServerSettings& server, const std::string& password,
                   const std::vector<SensorItem>& items);

    // The browse session, which also serves as the connection test. browseList reports its state.
    void browseStart(const SensorServerSettings& server, const std::string& password);
    void browseStop();
    void browseList(MqttBrowseCallback callback);

    // Sleep and wake, from the shell's power events.
    void suspend();
    void resume();

    // Submits a sensor_tick with the current time after afterMs. nullopt cancels the pending one. A pending
    // tick that is due no later than the new request is kept, so frequent snapshots cannot postpone it; a
    // tick due later than the new request is replaced by it.
    void setSensorTick(std::optional<int64_t> afterMs);

    // The monotonic clock the driver stamps its events with.
    uint64_t nowMs() const;

    // Cancels both timers, stops the browse session, disables the main session and closes every
    // connection. Only close effects run; nothing is submitted. Afterwards no event is delivered,
    // and later calls do nothing. Idempotent.
    void shutdown();

    // IMqttTransportSink. Called on transport threads; each event is posted to the executor, and
    // events for a connection the driver no longer holds open are dropped.
    void onOpened(uint64_t connection) override;
    void onReceived(uint64_t connection, std::vector<uint8_t> bytes) override;
    void onClosed(uint64_t connection, std::optional<std::string> error) override;

private:
    // Runs one event: send it to the core, then apply the reply. Caller holds run_ and is not stopped.
    std::optional<MqttStepResult> dispatch(const std::string& eventJson);
    // Parses one reply, arms the core timer and runs its effects in order. nullopt when the reply is invalid.
    std::optional<MqttStepResult> apply(const std::string& replyJson);
    // Runs effects in order. Only close effects run while shutdown() is in progress.
    void execute(const std::vector<MqttEffect>& effects);
    // Arms the core timer for an absolute deadline, or cancels it for nullopt.
    void applyDeadline(std::optional<uint64_t> deadlineMs);
    void cancelCoreTimer();
    void onCoreTimer(uint64_t epoch);
    void onSensorTimer(uint64_t epoch);
    // Cancels the sensor tick timer, if one is armed, and makes any callback already queued for it stale.
    void cancelSensorTimer();

    IMqttApi& api_;
    IMqttTransport& transport_;
    IMqttExecutor& executor_;
    IScheduler& scheduler_;
    IMqttClock& clock_;
    MqttCommandSink submit_;

    // Serializes every task and shutdown. Recursive, because an inline executor and synchronous
    // transports may re-enter the driver on the same thread. Timers never take it, so a timer
    // cancel may wait for a callback while it is held.
    std::recursive_mutex run_;
    bool stopped_ = false;
    bool closing_ = false;

    // The last configure body sent, without now_ms, so an unchanged configuration is not sent again.
    std::optional<std::string> lastConfigure_;
    // Connections opened and not yet closed. Events for any other connection are stale.
    std::set<uint64_t> live_;

    bool coreArmed_ = false;
    uint64_t coreDeadlineMs_ = 0;
    TimerId coreTimer_ = kInvalidTimerId;
    uint64_t coreEpoch_ = 0;

    bool sensorArmed_ = false;
    TimerId sensorTimer_ = kInvalidTimerId;
    uint64_t sensorEpoch_ = 0;
    // Clock time at which the armed sensor tick is due. Meaningful only while sensorArmed_ is set.
    uint64_t sensorDueMs_ = 0;
};

}  // namespace telaviva
