#include "TestHarness.h"

#include "Fakes.h"
#include "Platform/ScreensaverMonitor.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

using namespace std::chrono_literals;
using telaviva::FakeScheduler;
using telaviva::IScreensaverProbe;
using telaviva::ScreensaverMonitor;
using telaviva::ScreensaverState;

namespace {

// Answers from a field the test sets. std::nullopt simulates a failed query.
struct ScriptedProbe final : IScreensaverProbe {
    std::optional<bool> answer = false;
    int calls = 0;

    std::optional<bool> isRunning() override
    {
        ++calls;
        return answer;
    }
};

// Holds isRunning until the test opens the gate, so one read stays in flight on another thread.
struct GatedProbe final : IScreensaverProbe {
    std::mutex mutex;
    std::condition_variable cv;
    bool hold = false;     // Set before the read that should block.
    bool entered = false;  // Set once the held read is inside isRunning.
    bool open = false;     // Set by the test to let the held read return.
    int calls = 0;

    std::optional<bool> isRunning() override
    {
        std::unique_lock<std::mutex> lock(mutex);
        ++calls;
        if (hold) {
            entered = true;
            cv.notify_all();
            cv.wait(lock, [this] { return open; });
        }
        return false;
    }
};

// One char per published state: 'u' unknown, 'i' inactive, 'a' active, 'x' unavailable.
char code(ScreensaverState state)
{
    switch (state) {
    case ScreensaverState::Unknown:
        return 'u';
    case ScreensaverState::Inactive:
        return 'i';
    case ScreensaverState::Active:
        return 'a';
    case ScreensaverState::Unavailable:
        return 'x';
    }
    return '?';
}

std::string stateName(ScreensaverState state)
{
    return telaviva::screensaverStateString(state);
}

// Declare before the monitor so it outlives it.
struct Recorder {
    std::string published;

    std::function<void(ScreensaverState)> callback()
    {
        return [this](ScreensaverState state) { published += code(state); };
    }
};

}  // namespace

TEST(screensaver_nothing_runs_until_enabled)
{
    ScriptedProbe probe;
    Recorder rec;
    FakeScheduler scheduler;
    ScreensaverMonitor monitor(scheduler, probe, rec.callback());

    scheduler.advance(10000ms);
    CHECK_EQ(probe.calls, 0);
    CHECK_EQ(scheduler.pendingCount(), std::size_t{0});
    CHECK_EQ(rec.published, std::string(""));
    CHECK_EQ(stateName(monitor.state()), std::string("unknown"));
}

TEST(screensaver_enable_reads_at_once_and_sees_active_at_startup)
{
    ScriptedProbe probe;
    probe.answer = true;
    Recorder rec;
    FakeScheduler scheduler;
    ScreensaverMonitor monitor(scheduler, probe, rec.callback());

    monitor.setEnabled(true);
    CHECK_EQ(probe.calls, 1);
    CHECK_EQ(rec.published, std::string("a"));
    CHECK_EQ(stateName(monitor.state()), std::string("active"));
    CHECK_EQ(scheduler.pendingCount(), std::size_t{1});
}

TEST(screensaver_steady_state_publishes_once)
{
    ScriptedProbe probe;
    probe.answer = false;
    Recorder rec;
    FakeScheduler scheduler;
    ScreensaverMonitor monitor(scheduler, probe, rec.callback());

    monitor.setEnabled(true);
    scheduler.advance(2000ms);
    CHECK_EQ(probe.calls, 2);
    scheduler.advance(4000ms);
    CHECK_EQ(probe.calls, 4);
    CHECK_EQ(rec.published, std::string("i"));
}

TEST(screensaver_every_change_is_published)
{
    ScriptedProbe probe;
    probe.answer = false;
    Recorder rec;
    FakeScheduler scheduler;
    ScreensaverMonitor monitor(scheduler, probe, rec.callback());

    monitor.setEnabled(true);
    probe.answer = true;
    scheduler.advance(2000ms);
    probe.answer = false;
    scheduler.advance(2000ms);
    CHECK_EQ(rec.published, std::string("iai"));
    CHECK_EQ(stateName(monitor.state()), std::string("inactive"));
}

TEST(screensaver_disable_cancels_timer_and_publishes_unknown_once)
{
    ScriptedProbe probe;
    probe.answer = true;
    Recorder rec;
    FakeScheduler scheduler;
    ScreensaverMonitor monitor(scheduler, probe, rec.callback());

    monitor.setEnabled(true);
    monitor.setEnabled(false);
    CHECK_EQ(scheduler.pendingCount(), std::size_t{0});
    CHECK_EQ(stateName(monitor.state()), std::string("unknown"));

    scheduler.advance(10000ms);
    CHECK_EQ(probe.calls, 1);
    // Disabling again must not publish a second Unknown.
    monitor.setEnabled(false);
    scheduler.advance(10000ms);
    CHECK_EQ(probe.calls, 1);
    CHECK_EQ(rec.published, std::string("au"));
}

TEST(screensaver_reenable_reads_and_polls_again)
{
    ScriptedProbe probe;
    probe.answer = true;
    Recorder rec;
    FakeScheduler scheduler;
    ScreensaverMonitor monitor(scheduler, probe, rec.callback());

    monitor.setEnabled(true);
    monitor.setEnabled(false);
    monitor.setEnabled(true);
    CHECK_EQ(probe.calls, 2);
    // The first read after re-enabling publishes even though the value is unchanged.
    CHECK_EQ(rec.published, std::string("aua"));
    CHECK_EQ(scheduler.pendingCount(), std::size_t{1});

    probe.answer = false;
    scheduler.advance(2000ms);
    CHECK_EQ(rec.published, std::string("auai"));
}

TEST(screensaver_probe_failure_publishes_unavailable_and_recovers)
{
    ScriptedProbe probe;
    probe.answer = std::nullopt;
    Recorder rec;
    FakeScheduler scheduler;
    ScreensaverMonitor monitor(scheduler, probe, rec.callback());

    monitor.setEnabled(true);
    CHECK_EQ(stateName(monitor.state()), std::string("unavailable"));
    scheduler.advance(2000ms);
    CHECK_EQ(rec.published, std::string("x"));

    probe.answer = true;
    scheduler.advance(2000ms);
    CHECK_EQ(stateName(monitor.state()), std::string("active"));
    CHECK_EQ(rec.published, std::string("xa"));

    probe.answer = std::nullopt;
    scheduler.advance(2000ms);
    CHECK_EQ(rec.published, std::string("xax"));
    // Polling continues through failures.
    CHECK_EQ(scheduler.pendingCount(), std::size_t{1});
}

TEST(screensaver_tick_rearms_with_interval_and_tolerance)
{
    ScriptedProbe probe;
    Recorder rec;
    FakeScheduler scheduler;
    ScreensaverMonitor monitor(scheduler, probe, rec.callback());

    monitor.setEnabled(true);
    CHECK_EQ(scheduler.toleranceLog().size(), std::size_t{1});
    CHECK_EQ(scheduler.toleranceLog().back().count(), telaviva::toleranceFor(2000ms).count());

    scheduler.advance(1999ms);
    CHECK_EQ(probe.calls, 1);
    scheduler.advance(1ms);
    CHECK_EQ(probe.calls, 2);
    CHECK_EQ(scheduler.pendingCount(), std::size_t{1});
    CHECK_EQ(scheduler.toleranceLog().size(), std::size_t{2});
    CHECK_EQ(scheduler.toleranceLog().back().count(), telaviva::toleranceFor(2000ms).count());
}

TEST(screensaver_destruction_cancels_timer)
{
    ScriptedProbe probe;
    Recorder rec;
    FakeScheduler scheduler;
    {
        ScreensaverMonitor monitor(scheduler, probe, rec.callback());
        monitor.setEnabled(true);
        CHECK_EQ(scheduler.pendingCount(), std::size_t{1});
    }
    CHECK_EQ(scheduler.pendingCount(), std::size_t{0});
    scheduler.advance(10000ms);
    CHECK_EQ(probe.calls, 1);
}

TEST(screensaver_poll_now_publishes_change_at_once)
{
    ScriptedProbe probe;
    probe.answer = false;
    Recorder rec;
    FakeScheduler scheduler;
    ScreensaverMonitor monitor(scheduler, probe, rec.callback());

    monitor.setEnabled(true);
    probe.answer = true;
    monitor.pollNow();
    CHECK_EQ(probe.calls, 2);
    CHECK_EQ(rec.published, std::string("ia"));
    CHECK_EQ(stateName(monitor.state()), std::string("active"));

    // pollNow leaves the scheduled poll alone: one timer, and it still fires at the interval.
    CHECK_EQ(scheduler.pendingCount(), std::size_t{1});
    CHECK_EQ(scheduler.toleranceLog().size(), std::size_t{1});
    scheduler.advance(2000ms);
    CHECK_EQ(probe.calls, 3);
    CHECK_EQ(rec.published, std::string("ia"));
}

TEST(screensaver_poll_now_does_nothing_while_disabled)
{
    ScriptedProbe probe;
    probe.answer = true;
    Recorder rec;
    FakeScheduler scheduler;
    ScreensaverMonitor monitor(scheduler, probe, rec.callback());

    monitor.pollNow();
    CHECK_EQ(probe.calls, 0);
    CHECK_EQ(rec.published, std::string(""));
    CHECK_EQ(scheduler.pendingCount(), std::size_t{0});
    CHECK_EQ(stateName(monitor.state()), std::string("unknown"));

    // After a disable, pollNow reads nothing and publishes nothing.
    monitor.setEnabled(true);
    monitor.setEnabled(false);
    monitor.pollNow();
    CHECK_EQ(probe.calls, 1);
    CHECK_EQ(rec.published, std::string("au"));
}

TEST(screensaver_poll_now_does_not_republish_unchanged_state)
{
    ScriptedProbe probe;
    probe.answer = false;
    Recorder rec;
    FakeScheduler scheduler;
    ScreensaverMonitor monitor(scheduler, probe, rec.callback());

    monitor.setEnabled(true);
    monitor.pollNow();
    monitor.pollNow();
    CHECK_EQ(probe.calls, 3);
    CHECK_EQ(rec.published, std::string("i"));
    CHECK_EQ(stateName(monitor.state()), std::string("inactive"));
}

TEST(screensaver_disable_waits_for_read_in_flight_and_no_read_follows)
{
    GatedProbe probe;
    Recorder rec;
    FakeScheduler scheduler;
    ScreensaverMonitor monitor(scheduler, probe, rec.callback());

    monitor.setEnabled(true);
    CHECK_EQ(probe.calls, 1);

    {
        std::lock_guard<std::mutex> lock(probe.mutex);
        probe.hold = true;
    }
    // The read runs on its own thread and blocks inside the probe, as a scheduler thread would.
    std::thread reader([&monitor] { monitor.pollNow(); });
    {
        std::unique_lock<std::mutex> lock(probe.mutex);
        const bool entered = probe.cv.wait_for(lock, 5s, [&probe] { return probe.entered; });
        CHECK(entered);
    }

    // Disabling from another thread needs the publish lock that the held read owns, so it cannot finish yet.
    std::atomic<bool> disabled{false};
    std::thread disabler([&monitor, &disabled] {
        monitor.setEnabled(false);
        monitor.quiesce();
        disabled = true;
    });
    std::this_thread::sleep_for(50ms);
    CHECK(!disabled.load());

    {
        std::lock_guard<std::mutex> lock(probe.mutex);
        probe.open = true;
    }
    probe.cv.notify_all();
    reader.join();
    disabler.join();

    CHECK(disabled.load());
    CHECK_EQ(probe.calls, 2);
    // Only the disable publishes now: Unknown follows the Inactive from enabling.
    CHECK_EQ(rec.published, std::string("iu"));
    CHECK_EQ(scheduler.pendingCount(), std::size_t{0});

    // After the disable returned, neither a fired timer nor a manual poll reads the probe.
    scheduler.advance(10000ms);
    monitor.pollNow();
    CHECK_EQ(probe.calls, 2);
    CHECK_EQ(stateName(monitor.state()), std::string("unknown"));
}
