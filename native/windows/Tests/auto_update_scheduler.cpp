// Automatic update check: the timing rules, the preference stores and the one-shot scheduler, driven by a
// fake timer and a fake clock. Mirrors native/macos/Tests/AutoUpdateSchedulerTests.swift.
#include "TestHarness.h"
#include "Fakes.h"
#include "FakeUpdatePreferences.h"

#include "Platform/AutoUpdateScheduler.h"
#include "Platform/UpdateChecker.h"
#include "Platform/UpdatePreferences.h"

#include <windows.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <limits>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using telaviva::AutoUpdatePolicy;
using telaviva::AutoUpdateScheduler;
using telaviva::FakeUpdatePreferences;
using telaviva::IUpdatePreferences;
using telaviva::RegistryUpdatePreferences;

namespace {

constexpr std::int64_t kHour = 3600;
constexpr std::int64_t kInterval = AutoUpdatePolicy::kIntervalSeconds;
// Unix seconds; the same start instant as the Swift tests.
constexpr std::int64_t kTestStart = 1800000000;

// Scratch key for the registry store tests. It sits beside the app's own keys, not under them, and it is
// removed before and after each test, so no test touches the real user settings.
constexpr wchar_t kScratchRoot[] = L"Software\\TelaVivaOLED.UnitTests";
constexpr wchar_t kScratchKey[] = L"Software\\TelaVivaOLED.UnitTests\\UpdatePreferences";

// Removes the scratch tree when it is constructed and when it is destroyed.
class ScratchRegistry {
public:
    ScratchRegistry() { clear(); }
    ~ScratchRegistry() { clear(); }
    ScratchRegistry(const ScratchRegistry&) = delete;
    ScratchRegistry& operator=(const ScratchRegistry&) = delete;

private:
    static void clear() { RegDeleteTreeW(HKEY_CURRENT_USER, kScratchRoot); }
};

// A registry key whose name is unique to this process and run, removed when the object is destroyed. Used by the
// test of the production default, so no run can collide with another run or with the user's own settings.
class UniqueScratchKey {
public:
    UniqueScratchKey()
        : path_(L"Software\\TelaVivaOLED-Test-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
                std::to_wstring(GetTickCount64()))
    {
    }
    ~UniqueScratchKey() { RegDeleteTreeW(HKEY_CURRENT_USER, path_.c_str()); }
    UniqueScratchKey(const UniqueScratchKey&) = delete;
    UniqueScratchKey& operator=(const UniqueScratchKey&) = delete;

    const std::wstring& path() const { return path_; }

private:
    std::wstring path_;
};

// True when a value is stored and it equals expected.
bool isAttempt(const std::optional<std::int64_t>& stored, std::int64_t expected)
{
    return stored.has_value() && *stored == expected;
}

// The AutoUpdateCheck value as it is stored in the scratch key; nullopt when absent or not a DWORD.
std::optional<DWORD> rawAutoCheckValue()
{
    DWORD value = 0;
    DWORD bytes = static_cast<DWORD>(sizeof(value));
    if (RegGetValueW(HKEY_CURRENT_USER, kScratchKey, L"AutoUpdateCheck", RRF_RT_REG_DWORD, nullptr, &value,
                     &bytes) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    return value;
}

// The LastUpdateAttempt value as it is stored in the scratch key; nullopt when absent or not a QWORD.
std::optional<std::int64_t> rawLastAttemptValue()
{
    std::int64_t seconds = 0;
    DWORD bytes = static_cast<DWORD>(sizeof(seconds));
    if (RegGetValueW(HKEY_CURRENT_USER, kScratchKey, L"LastUpdateAttempt", RRF_RT_REG_QWORD, nullptr, &seconds,
                     &bytes) != ERROR_SUCCESS) {
        return std::nullopt;
    }
    return seconds;
}

// Records every timer the scheduler arms. Firing or cancelling a timer retires it, as Foundation would.
struct FakeTimers {
    struct Armed {
        std::int64_t delaySeconds;
        std::function<void()> action;
        bool live;
    };

    std::vector<Armed> armed;
    int cancels = 0;

    std::function<void()> schedule(std::int64_t delaySeconds, std::function<void()> action)
    {
        const std::size_t index = armed.size();
        armed.push_back(Armed{delaySeconds, std::move(action), true});
        return [this, index] { cancel(index); };
    }

    // Runs the action of the timer at index, as if it had fired. A cancelled timer's action still runs when it is
    // fired, which is how a late fire is tested.
    void fire(std::size_t index)
    {
        armed[index].live = false;
        // Copied first: the action may arm another timer, and that can reallocate armed.
        const std::function<void()> action = armed[index].action;
        action();
    }

    void cancel(std::size_t index)
    {
        ++cancels;
        armed[index].live = false;
    }

    std::size_t liveCount() const
    {
        std::size_t count = 0;
        for (const Armed& timer : armed) {
            if (timer.live) {
                ++count;
            }
        }
        return count;
    }

    // The delay of the only live timer, or -1 when there is not exactly one.
    std::int64_t liveDelay() const
    {
        std::int64_t delay = -1;
        std::size_t count = 0;
        for (const Armed& timer : armed) {
            if (timer.live) {
                delay = timer.delaySeconds;
                ++count;
            }
        }
        return count == 1 ? delay : -1;
    }
};

// Fails every request at the transport level, as an unreachable GitHub would, and counts the requests.
struct FailingHttp final : telaviva::IHttpGet {
    int calls = 0;

    telaviva::HttpResult get(const std::string&, const std::string&) override
    {
        ++calls;
        return telaviva::HttpResult{false, 0, ""};
    }
};

// A scheduler on a fake clock, a fake timer and a counting check, over any preference store. The scheduler is the
// last member, so it is destroyed first, while the timers and the clock it refers to are still alive.
struct SchedulerFixture {
    SchedulerFixture(IUpdatePreferences& preferences, std::int64_t startSeconds)
        : nowSeconds(startSeconds),
          store(preferences),
          scheduler(preferences,
                    [this] { return nowSeconds; },
                    [this](std::chrono::seconds delay, std::function<void()> action) {
                        return timers.schedule(delay.count(), std::move(action));
                    },
                    [this] { recordCheck(); })
    {
    }

    std::int64_t nowSeconds;
    IUpdatePreferences& store;
    FakeTimers timers;
    int checkCalls = 0;
    // The attempt time the store held when the check ran: it must already be stored.
    std::optional<std::int64_t> storedAtCheck;
    // Optional hook that runs inside the check, after it is counted.
    std::function<void()> onCheck;
    AutoUpdateScheduler scheduler;

private:
    void recordCheck()
    {
        ++checkCalls;
        storedAtCheck = store.lastAttemptUnixSeconds();
        if (onCheck) {
            onCheck();
        }
    }
};

}  // namespace

// Preference stores

TEST(update_preferences_fake_store_defaults_to_on_without_attempt)
{
    FakeUpdatePreferences store;
    CHECK(store.autoCheckEnabled());
    CHECK(!store.lastAttemptUnixSeconds().has_value());
}

TEST(update_preferences_fake_store_keeps_a_set_attempt)
{
    FakeUpdatePreferences store;
    CHECK(store.setLastAttemptUnixSeconds(kTestStart));
    CHECK(isAttempt(store.lastAttemptUnixSeconds(), kTestStart));
}

TEST(update_preferences_fake_store_failed_writes_report_false_and_keep_the_values)
{
    FakeUpdatePreferences store(true, kTestStart - kHour);
    store.setWritesFail(true);
    CHECK(!store.setAutoCheckEnabled(false));
    CHECK(store.autoCheckEnabled());
    CHECK(!store.setLastAttemptUnixSeconds(kTestStart));
    CHECK(isAttempt(store.lastAttemptUnixSeconds(), kTestStart - kHour));
}

TEST(update_preferences_registry_absent_value_reads_as_on)
{
    ScratchRegistry scratch;
    RegistryUpdatePreferences store(kScratchKey);
    CHECK(store.autoCheckEnabled());
    CHECK(!store.lastAttemptUnixSeconds().has_value());
}

TEST(update_preferences_registry_stored_false_wins_over_default)
{
    ScratchRegistry scratch;
    RegistryUpdatePreferences store(kScratchKey);
    CHECK(store.setAutoCheckEnabled(false));
    CHECK(!store.autoCheckEnabled());
    // A new object over the same key reads what was stored, as it does after a restart.
    const RegistryUpdatePreferences reopened(kScratchKey);
    CHECK(!reopened.autoCheckEnabled());
}

TEST(update_preferences_registry_switch_back_on_reads_as_on)
{
    ScratchRegistry scratch;
    RegistryUpdatePreferences store(kScratchKey);
    CHECK(store.setAutoCheckEnabled(false));
    CHECK(store.setAutoCheckEnabled(true));
    CHECK(store.autoCheckEnabled());
    const RegistryUpdatePreferences reopened(kScratchKey);
    CHECK(reopened.autoCheckEnabled());
}

TEST(update_preferences_registry_attempt_survives_reopening)
{
    ScratchRegistry scratch;
    RegistryUpdatePreferences store(kScratchKey);
    CHECK(store.setLastAttemptUnixSeconds(kTestStart - kHour));
    CHECK(isAttempt(store.lastAttemptUnixSeconds(), kTestStart - kHour));
    const RegistryUpdatePreferences reopened(kScratchKey);
    CHECK(isAttempt(reopened.lastAttemptUnixSeconds(), kTestStart - kHour));
}

TEST(update_preferences_registry_writes_dword_switch_and_qword_attempt)
{
    ScratchRegistry scratch;
    RegistryUpdatePreferences store(kScratchKey);
    CHECK(store.setAutoCheckEnabled(false));
    CHECK(store.setLastAttemptUnixSeconds(kTestStart));
    const std::optional<DWORD> autoCheck = rawAutoCheckValue();
    CHECK(autoCheck.has_value() && *autoCheck == DWORD{0});
    CHECK(isAttempt(rawLastAttemptValue(), kTestStart));
}

TEST(update_preferences_registry_unreadable_switch_reads_as_off)
{
    ScratchRegistry scratch;
    // A switch stored with the wrong type cannot be read, so the check stays off rather than contacting GitHub.
    CHECK(RegSetKeyValueW(HKEY_CURRENT_USER, kScratchKey, L"AutoUpdateCheck", REG_SZ, L"0",
                          static_cast<DWORD>(sizeof(L"0"))) == ERROR_SUCCESS);
    const RegistryUpdatePreferences store(kScratchKey);
    CHECK(!store.autoCheckEnabled());
}

TEST(update_preferences_registry_wrong_typed_attempt_reads_as_no_attempt)
{
    ScratchRegistry scratch;
    // A string under the attempt value cannot be read as a QWORD, so it reads as no attempt.
    CHECK(RegSetKeyValueW(HKEY_CURRENT_USER, kScratchKey, L"LastUpdateAttempt", REG_SZ, L"1800000000",
                          static_cast<DWORD>(sizeof(L"1800000000"))) == ERROR_SUCCESS);
    const RegistryUpdatePreferences store(kScratchKey);
    CHECK(!store.lastAttemptUnixSeconds().has_value());
    CHECK(store.autoCheckEnabled());
}

TEST(update_preferences_registry_production_default_is_on_on_a_unique_key)
{
    UniqueScratchKey scratch;
    // The key exists because an attempt was stored, but the switch never was: the production default reads it as on.
    RegistryUpdatePreferences writer(scratch.path());
    CHECK(writer.setLastAttemptUnixSeconds(kTestStart));
    const RegistryUpdatePreferences reader(scratch.path());
    CHECK(reader.autoCheckEnabled());
    CHECK(isAttempt(reader.lastAttemptUnixSeconds(), kTestStart));
}

// Policy: isDue

TEST(auto_update_is_due_false_when_off_even_when_long_overdue)
{
    CHECK(!AutoUpdatePolicy::isDue(false, kTestStart - 10 * 24 * kHour, kTestStart));
}

TEST(auto_update_is_due_true_without_attempt)
{
    CHECK(AutoUpdatePolicy::isDue(true, std::nullopt, kTestStart));
}

TEST(auto_update_is_due_false_just_before_six_hours)
{
    // 5 h 59 min 59 s after the attempt.
    CHECK(!AutoUpdatePolicy::isDue(true, kTestStart - (6 * kHour - 1), kTestStart));
}

TEST(auto_update_is_due_true_at_exactly_six_hours)
{
    CHECK(AutoUpdatePolicy::isDue(true, kTestStart - 6 * kHour, kTestStart));
}

TEST(auto_update_is_due_true_when_clock_moved_back)
{
    // The attempt lies one hour after now, as it does when the clock is set back.
    CHECK(AutoUpdatePolicy::isDue(true, kTestStart + kHour, kTestStart));
}

// Policy: delay

TEST(auto_update_delay_is_zero_without_attempt)
{
    CHECK_EQ(AutoUpdatePolicy::delay(std::nullopt, kTestStart), std::int64_t{0});
}

TEST(auto_update_delay_is_zero_when_overdue)
{
    CHECK_EQ(AutoUpdatePolicy::delay(kTestStart - 7 * kHour, kTestStart), std::int64_t{0});
    CHECK_EQ(AutoUpdatePolicy::delay(kTestStart - 6 * kHour, kTestStart), std::int64_t{0});
}

TEST(auto_update_delay_is_the_remaining_time)
{
    CHECK_EQ(AutoUpdatePolicy::delay(kTestStart - 4 * kHour, kTestStart), 2 * kHour);
}

TEST(auto_update_delay_is_never_above_the_interval)
{
    // A clock moved back gives no wait, and a fresh attempt gives the full interval and no more.
    CHECK_EQ(AutoUpdatePolicy::delay(kTestStart + kHour, kTestStart), std::int64_t{0});
    CHECK_EQ(AutoUpdatePolicy::delay(kTestStart, kTestStart), kInterval);
}

TEST(auto_update_delay_stays_between_zero_and_interval)
{
    const std::int64_t offsets[] = {-100 * kHour, -6 * kHour, -1, 0, kHour};
    for (const std::int64_t offset : offsets) {
        const std::int64_t remaining = AutoUpdatePolicy::delay(kTestStart + offset, kTestStart);
        CHECK(remaining >= 0 && remaining <= kInterval);
    }
}

TEST(auto_update_corrupt_attempt_values_do_not_overflow)
{
    // Extreme stored values, as a corrupt registry could hold them: the arithmetic must not overflow.
    const std::int64_t lowest = (std::numeric_limits<std::int64_t>::min)();
    const std::int64_t highest = (std::numeric_limits<std::int64_t>::max)();
    CHECK(AutoUpdatePolicy::isDue(true, lowest, kTestStart));
    CHECK_EQ(AutoUpdatePolicy::delay(lowest, kTestStart), std::int64_t{0});
    CHECK(AutoUpdatePolicy::isDue(true, highest, kTestStart));
    CHECK_EQ(AutoUpdatePolicy::delay(highest, kTestStart), std::int64_t{0});
}

// Scheduler

TEST(auto_update_start_with_due_preference_arms_no_delay)
{
    FakeUpdatePreferences store;
    SchedulerFixture f(store, kTestStart);
    f.scheduler.start();
    CHECK_EQ(f.timers.liveCount(), std::size_t{1});
    CHECK_EQ(f.timers.liveDelay(), std::int64_t{0});
    CHECK_EQ(f.checkCalls, 0);
}

TEST(auto_update_start_with_recent_attempt_arms_the_remaining_delay)
{
    FakeUpdatePreferences store(true, kTestStart - kHour);
    SchedulerFixture f(store, kTestStart);
    f.scheduler.start();
    CHECK_EQ(f.timers.liveCount(), std::size_t{1});
    CHECK_EQ(f.timers.liveDelay(), 5 * kHour);
}

TEST(auto_update_start_with_attempt_exactly_six_hours_old_arms_no_delay)
{
    FakeUpdatePreferences store(true, kTestStart - kInterval);
    SchedulerFixture f(store, kTestStart);
    f.scheduler.start();
    CHECK_EQ(f.timers.liveCount(), std::size_t{1});
    CHECK_EQ(f.timers.liveDelay(), std::int64_t{0});
    CHECK_EQ(f.checkCalls, 0);
}

TEST(auto_update_start_while_switched_off_arms_nothing)
{
    FakeUpdatePreferences store(false);
    SchedulerFixture f(store, kTestStart);
    f.scheduler.start();
    CHECK(f.timers.armed.empty());
}

TEST(auto_update_fire_stores_the_attempt_before_the_check_and_runs_it_once)
{
    FakeUpdatePreferences store;
    SchedulerFixture f(store, kTestStart);
    f.scheduler.start();
    f.timers.fire(0);
    CHECK_EQ(f.checkCalls, 1);
    CHECK(isAttempt(f.storedAtCheck, kTestStart));
    CHECK(isAttempt(store.lastAttemptUnixSeconds(), kTestStart));
}

TEST(auto_update_fire_arms_a_full_interval_after_the_check)
{
    FakeUpdatePreferences store;
    SchedulerFixture f(store, kTestStart);
    f.scheduler.start();
    f.timers.fire(0);
    CHECK_EQ(f.timers.liveCount(), std::size_t{1});
    CHECK_EQ(f.timers.liveDelay(), kInterval);
}

TEST(auto_update_fire_with_failed_attempt_write_sends_no_request_and_arms_six_hours)
{
    FakeUpdatePreferences store;
    store.setWritesFail(true);
    SchedulerFixture f(store, kTestStart);
    f.scheduler.start();
    CHECK_EQ(f.timers.liveDelay(), std::int64_t{0});
    f.timers.fire(0);
    // The attempt could not be stored, so no request is sent; the next timer is still armed.
    CHECK_EQ(f.checkCalls, 0);
    CHECK(!store.lastAttemptUnixSeconds().has_value());
    CHECK_EQ(f.timers.liveCount(), std::size_t{1});
    CHECK_EQ(f.timers.liveDelay(), kInterval);
    // Once the store accepts writes again, the timer that was armed runs the check.
    store.setWritesFail(false);
    f.nowSeconds = kTestStart + kInterval;
    f.timers.fire(1);
    CHECK_EQ(f.checkCalls, 1);
    CHECK(isAttempt(store.lastAttemptUnixSeconds(), kTestStart + kInterval));
}

TEST(auto_update_start_twice_leaves_one_live_timer)
{
    FakeUpdatePreferences store;
    SchedulerFixture f(store, kTestStart);
    f.scheduler.start();
    f.scheduler.start();
    CHECK_EQ(f.timers.armed.size(), std::size_t{2});
    CHECK_EQ(f.timers.cancels, 1);
    CHECK_EQ(f.timers.liveCount(), std::size_t{1});
}

TEST(auto_update_switch_off_cancels_the_timer_and_a_late_fire_does_nothing)
{
    FakeUpdatePreferences store;
    SchedulerFixture f(store, kTestStart);
    f.scheduler.start();
    store.setAutoCheckEnabled(false);
    f.scheduler.preferenceChanged();
    CHECK_EQ(f.timers.cancels, 1);
    CHECK_EQ(f.timers.liveCount(), std::size_t{0});
    // The cancelled timer fires anyway, as a late Foundation fire would.
    f.timers.fire(0);
    CHECK_EQ(f.checkCalls, 0);
    CHECK_EQ(f.timers.armed.size(), std::size_t{1});
    CHECK(!store.lastAttemptUnixSeconds().has_value());
}

TEST(auto_update_switch_on_arms_the_due_check_at_once)
{
    FakeUpdatePreferences store(false);
    SchedulerFixture f(store, kTestStart);
    f.scheduler.start();
    store.setAutoCheckEnabled(true);
    f.scheduler.preferenceChanged();
    CHECK_EQ(f.timers.liveCount(), std::size_t{1});
    CHECK_EQ(f.timers.liveDelay(), std::int64_t{0});
    CHECK(store.autoCheckEnabled());
}

TEST(auto_update_fire_while_not_due_skips_the_check_and_arms_the_remainder)
{
    const std::int64_t attempt = kTestStart - kHour;
    FakeUpdatePreferences store(true, attempt);
    SchedulerFixture f(store, kTestStart);
    f.scheduler.start();
    f.timers.fire(0);
    CHECK_EQ(f.checkCalls, 0);
    CHECK(isAttempt(store.lastAttemptUnixSeconds(), attempt));
    CHECK_EQ(f.timers.liveCount(), std::size_t{1});
    CHECK_EQ(f.timers.liveDelay(), 5 * kHour);
}

TEST(auto_update_fire_with_switch_off_runs_no_check)
{
    FakeUpdatePreferences store;
    SchedulerFixture f(store, kTestStart);
    f.scheduler.start();
    // The switch changes without preferenceChanged(), so the fire itself must read the switch.
    store.setAutoCheckEnabled(false);
    f.timers.fire(0);
    CHECK_EQ(f.checkCalls, 0);
    CHECK_EQ(f.timers.armed.size(), std::size_t{1});
    CHECK(!store.lastAttemptUnixSeconds().has_value());
}

TEST(auto_update_timer_fired_at_its_due_time_runs_the_check)
{
    FakeUpdatePreferences store(true, kTestStart - 5 * kHour);
    SchedulerFixture f(store, kTestStart);
    f.scheduler.start();
    CHECK_EQ(f.timers.liveDelay(), kHour);
    // The clock reaches the armed due time before the timer fires.
    f.nowSeconds = kTestStart + kHour;
    f.timers.fire(0);
    CHECK_EQ(f.checkCalls, 1);
    CHECK(isAttempt(store.lastAttemptUnixSeconds(), kTestStart + kHour));
    CHECK_EQ(f.timers.liveDelay(), kInterval);
}

TEST(auto_update_clock_behind_the_attempt_counts_as_due_and_runs_the_check)
{
    FakeUpdatePreferences store(true, kTestStart - kHour);
    SchedulerFixture f(store, kTestStart);
    f.scheduler.start();
    CHECK_EQ(f.timers.liveDelay(), 5 * kHour);
    // The clock moves back to before the attempt, and then the armed timer fires.
    f.nowSeconds = kTestStart - 2 * kHour;
    f.timers.fire(0);
    CHECK_EQ(f.checkCalls, 1);
    CHECK(isAttempt(store.lastAttemptUnixSeconds(), kTestStart - 2 * kHour));
}

TEST(auto_update_scheduler_rearms_one_interval_after_each_attempt)
{
    FakeUpdatePreferences store;
    SchedulerFixture f(store, kTestStart);
    f.scheduler.start();
    // The check reports nothing back to the scheduler, so the schedule does not depend on its outcome.
    // The request-failure test below runs a real checker that fails.
    f.timers.fire(0);
    CHECK_EQ(f.checkCalls, 1);
    CHECK(isAttempt(store.lastAttemptUnixSeconds(), kTestStart));
    CHECK_EQ(f.timers.liveCount(), std::size_t{1});
    CHECK_EQ(f.timers.liveDelay(), kInterval);
    // The next attempt is the one six hours later, not a retry.
    f.nowSeconds = kTestStart + kInterval;
    f.timers.fire(1);
    CHECK_EQ(f.checkCalls, 2);
    CHECK(isAttempt(store.lastAttemptUnixSeconds(), kTestStart + kInterval));
}

TEST(auto_update_scheduler_failed_request_settles_failed_and_keeps_the_six_hour_timer)
{
    FakeUpdatePreferences store;
    FakeTimers timers;
    std::int64_t nowSeconds = kTestStart;
    auto clock = std::make_shared<telaviva::FakeClock>();
    auto http = std::make_shared<FailingHttp>();
    // A real checker whose runner runs each job inline. The transport fails, so the evaluator is never reached.
    telaviva::UpdateChecker checker(
        "0.1.0", http,
        [](const std::string&, int, const std::string&) { return std::optional<telaviva::UpdateOutcome>(); }, clock,
        [](std::function<void()> job) { job(); });
    AutoUpdateScheduler scheduler(
        store, [&nowSeconds] { return nowSeconds; },
        [&timers](std::chrono::seconds delay, std::function<void()> action) {
            return timers.schedule(delay.count(), std::move(action));
        },
        [&checker] { checker.checkNow(); });

    scheduler.start();
    CHECK_EQ(timers.liveDelay(), std::int64_t{0});
    timers.fire(0);

    CHECK_EQ(http->calls, 1);
    CHECK(checker.state().kind == telaviva::UpdateKind::Failed);
    CHECK(isAttempt(store.lastAttemptUnixSeconds(), kTestStart));
    CHECK_EQ(timers.liveCount(), std::size_t{1});
    CHECK_EQ(timers.liveDelay(), kInterval);
}

TEST(auto_update_stop_cancels_the_timer_and_a_late_fire_does_nothing)
{
    FakeUpdatePreferences store;
    SchedulerFixture f(store, kTestStart);
    f.scheduler.start();
    f.scheduler.stop();
    CHECK_EQ(f.timers.cancels, 1);
    CHECK_EQ(f.timers.liveCount(), std::size_t{0});
    f.timers.fire(0);
    CHECK_EQ(f.checkCalls, 0);
    CHECK_EQ(f.timers.armed.size(), std::size_t{1});
}

TEST(auto_update_stop_during_the_check_does_not_rearm)
{
    FakeUpdatePreferences store;
    SchedulerFixture f(store, kTestStart);
    f.scheduler.start();
    f.onCheck = [&f] { f.scheduler.stop(); };
    f.timers.fire(0);
    CHECK_EQ(f.checkCalls, 1);
    CHECK_EQ(f.timers.liveCount(), std::size_t{0});
    CHECK_EQ(f.timers.armed.size(), std::size_t{1});
}

TEST(auto_update_restart_over_the_registry_does_not_repeat_the_request)
{
    ScratchRegistry scratch;
    // First launch: the check runs once and stores the attempt under the scratch key.
    RegistryUpdatePreferences firstStore(kScratchKey);
    SchedulerFixture first(firstStore, kTestStart);
    first.scheduler.start();
    first.timers.fire(0);
    CHECK_EQ(first.checkCalls, 1);

    // A restart one hour later, on a new store over the same key.
    RegistryUpdatePreferences secondStore(kScratchKey);
    SchedulerFixture second(secondStore, kTestStart + kHour);
    second.scheduler.start();
    CHECK_EQ(second.checkCalls, 0);
    CHECK_EQ(second.timers.liveCount(), std::size_t{1});
    CHECK_EQ(second.timers.liveDelay(), 5 * kHour);
}
