#pragma once
// Background update check: the timing rules and a one-shot scheduler. Mirrors
// native/macos/TelaViva/AutoUpdateScheduler.swift. The scheduler owns no thread and no timer;
// the host supplies the timer through ScheduleFn.
#include "UpdatePreferences.h"

#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>

namespace telaviva {

// Timing rules for the background check. Pure: the caller passes the current time in Unix seconds.
struct AutoUpdatePolicy {
    // Minimum time between two attempts, whether they succeed or not: 6 hours.
    static constexpr std::int64_t kIntervalSeconds = 6 * 3600;

    // True when an attempt should run now. A switched-off check is never due.
    static bool isDue(bool enabled, std::optional<std::int64_t> lastAttempt, std::int64_t now);

    // Seconds from now until the next attempt, between 0 and kIntervalSeconds. Returns 0 when due, ignoring the switch.
    static std::int64_t delay(std::optional<std::int64_t> lastAttempt, std::int64_t now);
};

// Arms one one-shot timer for the next background check. When it fires, it runs the check if due and the attempt
// time can be stored, and arms the next one either way.
//
// Threading: every call to the scheduler and every timer fire must happen on one thread, the UI dispatcher of
// the host. The host's timer must not fire before ScheduleFn returns. A fire that arrives after stop(), or after
// the switch was turned off, does nothing: a generation counter tells such a fire apart from the live timer.
class AutoUpdateScheduler {
public:
    // Cancels the timer. Safe to call after the timer has fired.
    using Cancel = std::function<void()>;
    // Arms one one-shot timer that calls action after delay, and returns the function that cancels it.
    using ScheduleFn = std::function<Cancel(std::chrono::seconds delay, std::function<void()> action)>;
    // The current time in Unix seconds.
    using Clock = std::function<std::int64_t()>;

    // performCheck runs one background check (UpdateChecker::checkNow). preferences must outlive the scheduler.
    AutoUpdateScheduler(IUpdatePreferences& preferences, Clock now, ScheduleFn schedule,
                        std::function<void()> performCheck);
    ~AutoUpdateScheduler();

    AutoUpdateScheduler(const AutoUpdateScheduler&) = delete;
    AutoUpdateScheduler& operator=(const AutoUpdateScheduler&) = delete;

    // Arms the first timer. Safe to call more than once: the earlier timer is cancelled.
    void start();

    // Call after the host has changed the switch in the preferences. Cancels the pending timer and,
    // when the switch is on, arms one again.
    void preferenceChanged();

    // Cancels the pending timer. Nothing runs again until start() or preferenceChanged().
    void stop();

private:
    // Cancels the pending timer and, when the switch is on, arms one for the remaining delay.
    void reschedule();
    // Advances the generation, so every armed timer becomes stale, and cancels the pending timer.
    void cancelPending();
    void arm(std::chrono::seconds delay);
    void fire(std::uint64_t generation);

    IUpdatePreferences& preferences_;
    Clock now_;
    ScheduleFn schedule_;
    std::function<void()> performCheck_;
    // Cancels the single pending timer, if there is one.
    Cancel pending_;
    // Advanced by every cancel, so a timer armed before the last cancel cannot act.
    std::uint64_t generation_ = 0;
};

}  // namespace telaviva
