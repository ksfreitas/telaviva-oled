#pragma once
// UI-free state machine for the brightness recovery chain (ADR 0044). It owns the BrightnessRecoveryPolicy
// schedule, the generation counter, the armed-timer state and the gave-up flag. The host supplies the one-shot
// timer, the DDC refresh, the pending check and the log through Callbacks, so the chain can be tested without WinRT.
//
// Not thread-safe by design: every call, every callback and the host's timer tick run on the UI thread.
// DdcController's refresh-done callback runs on the DDC executor, so the host must marshal it to the UI thread
// before it calls onRefreshDone().
//
// Host wiring: startTimer() starts a one-shot timer. The host captures generation() at that moment and passes the
// captured value to onTimerTick() from the tick handler, so a tick queued before a reset or stop does nothing.
// refresh() may call onRefreshDone() before it returns; onTimerTick() clears the armed state first, so that works.
//
// Timing: the next attempt is armed only from onRefreshDone(), so each delay is measured from the end of the
// previous refresh. A tick does not restore the budget; only reset() does.
#include "BrightnessRecoveryPolicy.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <string>

namespace telaviva {

class BrightnessRecoveryController final {
public:
    struct Callbacks {
        // Starts the one-shot timer. Called only when no timer is armed.
        std::function<void(std::chrono::milliseconds delay)> startTimer;
        // Stops the timer if it runs. A tick that is already queued is ignored through the generation check.
        std::function<void()> stopTimer;
        // True while a known monitor's initial brightness read has failed (DdcController::hasPendingBrightnessRecovery).
        std::function<bool()> hasPending;
        // Starts one DDC refresh (DdcController::refresh).
        std::function<void()> refresh;
        // Records one diagnostic event, for example "brightness_recovery_attempt" or "brightness_recovery_gave_up".
        std::function<void(const std::string& event)> log;
    };

    explicit BrightnessRecoveryController(Callbacks callbacks);

    BrightnessRecoveryController(const BrightnessRecoveryController&) = delete;
    BrightnessRecoveryController& operator=(const BrightnessRecoveryController&) = delete;

    // Starts a new generation with the full schedule: stops the timer, clears the gave-up flag and arms at once when
    // a monitor is pending. Does nothing after stop().
    void reset();

    // Called when a refresh pass has finished. Arms the next attempt when a monitor is pending and no timer is armed.
    void onRefreshDone();

    // Called from the host's tick with the generation captured when the timer started. A stale generation does
    // nothing. Otherwise the armed state is cleared and refresh() runs; the budget is not touched.
    void onTimerTick(std::uint64_t capturedGeneration);

    // Ends the chain: new generation, timer stopped, nothing armed again. Called at shutdown.
    void stop();

    // The current generation, read by the host when it starts a timer.
    std::uint64_t generation() const;

private:
    // Arms the next attempt when a monitor is pending, no timer is armed and the schedule has budget left.
    void arm();

    Callbacks callbacks_;
    BrightnessRecoveryPolicy policy_;
    std::uint64_t generation_ = 0;
    bool armed_ = false;         // a timer is scheduled and has not fired yet
    bool gaveUpLogged_ = false;  // "brightness_recovery_gave_up" was logged since the last reset
    bool stopped_ = false;
};

}  // namespace telaviva
