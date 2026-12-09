#include "AutoUpdateScheduler.h"

#include <utility>

namespace telaviva {

bool AutoUpdatePolicy::isDue(bool enabled, std::optional<std::int64_t> lastAttempt, std::int64_t now)
{
    if (!enabled) {
        return false;
    }
    if (!lastAttempt) {
        return true;
    }
    // A clock moved back must not postpone the check, so it counts as due.
    if (now < *lastAttempt) {
        return true;
    }
    // Same as now - lastAttempt >= kIntervalSeconds, but without subtracting, so a corrupt stored value cannot overflow.
    return *lastAttempt <= now - kIntervalSeconds;
}

std::int64_t AutoUpdatePolicy::delay(std::optional<std::int64_t> lastAttempt, std::int64_t now)
{
    // No attempt, a clock moved back, or the interval already elapsed: due, so no wait.
    // Compared without subtracting, so a corrupt stored value cannot overflow.
    if (!lastAttempt || now < *lastAttempt || *lastAttempt <= now - kIntervalSeconds) {
        return 0;
    }
    // Here now - kIntervalSeconds < lastAttempt <= now, so the remaining time lies in (0, kIntervalSeconds].
    return *lastAttempt + kIntervalSeconds - now;
}

AutoUpdateScheduler::AutoUpdateScheduler(IUpdatePreferences& preferences, Clock now, ScheduleFn schedule,
                                         std::function<void()> performCheck)
    : preferences_(preferences),
      now_(std::move(now)),
      schedule_(std::move(schedule)),
      performCheck_(std::move(performCheck))
{
}

AutoUpdateScheduler::~AutoUpdateScheduler()
{
    stop();
}

void AutoUpdateScheduler::start()
{
    reschedule();
}

void AutoUpdateScheduler::preferenceChanged()
{
    reschedule();
}

void AutoUpdateScheduler::stop()
{
    cancelPending();
}

void AutoUpdateScheduler::reschedule()
{
    cancelPending();
    if (!preferences_.autoCheckEnabled()) {
        return;
    }
    arm(std::chrono::seconds(AutoUpdatePolicy::delay(preferences_.lastAttemptUnixSeconds(), now_())));
}

void AutoUpdateScheduler::cancelPending()
{
    ++generation_;
    // Take the cancel out before calling it, so a cancel that re-enters the scheduler finds nothing pending.
    Cancel cancel = std::move(pending_);
    pending_ = nullptr;
    if (cancel) {
        cancel();
    }
}

void AutoUpdateScheduler::arm(std::chrono::seconds delay)
{
    const std::uint64_t generation = generation_;
    pending_ = schedule_(delay, [this, generation] { fire(generation); });
}

void AutoUpdateScheduler::fire(std::uint64_t generation)
{
    // A timer armed before the last cancel (a late fire after stop() or after a switch change) does nothing.
    if (generation != generation_) {
        return;
    }
    // The timer that fired is no longer pending, so there is nothing left to cancel.
    pending_ = nullptr;
    if (!preferences_.autoCheckEnabled()) {
        return;
    }
    const std::int64_t current = now_();
    if (!AutoUpdatePolicy::isDue(true, preferences_.lastAttemptUnixSeconds(), current)) {
        // Fired before the attempt is due: wait for the remainder.
        reschedule();
        return;
    }
    // Store the attempt before the request, so a restart does not send a second one. When the store refuses the
    // write, the request is not sent: without a stored attempt a restart would not know it was already made.
    if (preferences_.setLastAttemptUnixSeconds(current)) {
        performCheck_();
    }
    // performCheck_ may have stopped the scheduler or changed the switch, and re-armed it.
    // The next timer is armed here only when that did not happen; it is armed even when the request was not sent.
    if (generation == generation_) {
        arm(std::chrono::seconds(AutoUpdatePolicy::kIntervalSeconds));
    }
}

}  // namespace telaviva
