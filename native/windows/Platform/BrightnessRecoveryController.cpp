#include "BrightnessRecoveryController.h"

#include <optional>
#include <utility>

namespace telaviva {

BrightnessRecoveryController::BrightnessRecoveryController(Callbacks callbacks) : callbacks_(std::move(callbacks)) {}

void BrightnessRecoveryController::reset()
{
    if (stopped_) {
        return;
    }
    ++generation_;
    callbacks_.stopTimer();
    armed_ = false;
    policy_.reset();
    gaveUpLogged_ = false;
    arm();
}

void BrightnessRecoveryController::onRefreshDone()
{
    arm();
}

void BrightnessRecoveryController::onTimerTick(std::uint64_t capturedGeneration)
{
    if (stopped_ || capturedGeneration != generation_) {
        return;
    }
    // Cleared before refresh(), so a refresh that finishes inline can arm the next attempt.
    armed_ = false;
    callbacks_.refresh();
}

void BrightnessRecoveryController::stop()
{
    stopped_ = true;
    ++generation_;
    armed_ = false;
    callbacks_.stopTimer();
}

std::uint64_t BrightnessRecoveryController::generation() const
{
    return generation_;
}

void BrightnessRecoveryController::arm()
{
    if (stopped_ || armed_ || !callbacks_.hasPending()) {
        return;
    }
    const std::optional<std::chrono::seconds> delay = policy_.nextDelay();
    if (!delay) {
        if (!gaveUpLogged_) {
            gaveUpLogged_ = true;
            callbacks_.log("brightness_recovery_gave_up");
        }
        return;
    }
    callbacks_.log("brightness_recovery_attempt");
    armed_ = true;
    callbacks_.startTimer(std::chrono::duration_cast<std::chrono::milliseconds>(*delay));
}

}  // namespace telaviva
