// Tests for the session lock coordinator: one lock per token, the confirmation window, the screensaver
// absence action and the lock_result reports. The locker, starter, probe and timers are fakes, so no test
// locks the real session or starts a screensaver. The race test uses the real thread-pool timers, whose
// callbacks run on pool threads.
#include "TestHarness.h"
#include "Fakes.h"
#include "Platform/JsonCodec.h"
#include "Platform/LockCoordinator.h"
#include "Platform/Scheduler.h"
#include "Platform/ScreensaverMonitor.h"
#include "Platform/ScreensaverStarter.h"
#include "Platform/SessionLocker.h"

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace {

using telaviva::FakeScheduler;
using telaviva::LockCoordinator;
using telaviva::LockSnapshot;
using telaviva::TimerId;

// Removes whitespace outside string literals so checks ignore formatting.
std::string compact(const std::string& json)
{
    std::string out;
    bool inString = false;
    bool escaped = false;
    for (const char c : json) {
        if (inString) {
            out.push_back(c);
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                inString = false;
            }
        } else if (c == '"') {
            inString = true;
            out.push_back(c);
        } else if (!std::isspace(static_cast<unsigned char>(c))) {
            out.push_back(c);
        }
    }
    return out;
}

// Counts the lock calls and answers with a scripted result. onLock, when set, runs inside the
// call, as a session lock event could be delivered while the request is being made.
class FakeLocker final : public telaviva::ISessionLocker {
public:
    bool lock() override
    {
        ++calls;
        if (onLock) {
            onLock();
        }
        return answer;
    }

    int calls = 0;
    bool answer = true;
    std::function<void()> onLock;
};

// Counts the start calls and answers with a scripted outcome.
class FakeStarter final : public telaviva::IScreensaverStarter {
public:
    telaviva::SaverStart start() override
    {
        ++calls;
        return answer;
    }

    int calls = 0;
    telaviva::SaverStart answer = telaviva::SaverStart::Requested;
};

// Answers from a field the test sets, as the screensaver monitor tests do. std::nullopt simulates a failed query.
class ScriptedProbe final : public telaviva::IScreensaverProbe {
public:
    std::optional<bool> isRunning() override
    {
        ++calls;
        return answer;
    }

    std::optional<bool> answer = false;
    int calls = 0;
};

// The lock block the core sends in stage requested for token.
LockSnapshot requestedLock(uint64_t token)
{
    LockSnapshot lock;
    lock.enabled = true;
    lock.stage = "requested";
    lock.requested = true;
    lock.token = token;
    return lock;
}

// The lock block the core sends in stage requested for token, when the fixed action is the screensaver.
LockSnapshot requestedScreensaver(uint64_t token)
{
    LockSnapshot lock = requestedLock(token);
    lock.action = "screensaver";
    return lock;
}

// The compact lock_result at index, or a marker when fewer results were submitted.
std::string resultAt(const std::vector<std::string>& submitted, std::size_t index)
{
    return index < submitted.size() ? compact(submitted[index]) : std::string("<none>");
}

// Forwards to a FakeScheduler and logs every timer id it hands out and every id it is asked to
// cancel, so tests can check that each window is cancelled by its own id and never by an invalid one.
class CancelCheckedScheduler final : public telaviva::IScheduler {
public:
    explicit CancelCheckedScheduler(FakeScheduler& inner) : inner_(inner) {}

    TimerId scheduleOnce(std::chrono::milliseconds delay, std::chrono::milliseconds tolerance,
                         std::function<void()> fn) override
    {
        const TimerId id = inner_.scheduleOnce(delay, tolerance, std::move(fn));
        scheduled.push_back(id);
        return id;
    }

    void cancel(TimerId id) override
    {
        cancelled.push_back(id);
        inner_.cancel(id);
    }

    std::vector<TimerId> scheduled;
    std::vector<TimerId> cancelled;

private:
    FakeScheduler& inner_;
};

// Refuses every timer, as a failed timer creation would.
class RefusingScheduler final : public telaviva::IScheduler {
public:
    TimerId scheduleOnce(std::chrono::milliseconds, std::chrono::milliseconds, std::function<void()>) override
    {
        ++attempts;
        return telaviva::kInvalidTimerId;
    }

    void cancel(TimerId id) override { cancelled.push_back(id); }

    int attempts = 0;
    std::vector<TimerId> cancelled;
};

// Collects compact results from any thread, for sinks that run on scheduler threads.
class ResultLog {
public:
    void add(const std::string& json)
    {
        std::lock_guard<std::mutex> guard(mutex_);
        items_.push_back(compact(json));
    }

    std::vector<std::string> items() const
    {
        std::lock_guard<std::mutex> guard(mutex_);
        return items_;
    }

private:
    mutable std::mutex mutex_;
    std::vector<std::string> items_;
};

// Polls ready until it returns true or bound passes. Returns whether ready held.
bool waitUntilTrue(const std::function<bool()>& ready, std::chrono::milliseconds bound)
{
    const auto deadline = std::chrono::steady_clock::now() + bound;
    while (!ready()) {
        if (std::chrono::steady_clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
    return true;
}

}  // namespace

TEST(session_lock_one_lock_per_token)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});

    coordinator.onSnapshotLock(requestedLock(1));
    CHECK_EQ(locker.calls, 1);
    CHECK_EQ(scheduler.pendingCount(), std::size_t{1});
    // Nothing is reported until the session lock event or the timeout.
    CHECK_EQ(submitted.size(), std::size_t{0});

    coordinator.onSessionLocked();
    CHECK_EQ(submitted.size(), std::size_t{1});
    CHECK_EQ(resultAt(submitted, 0), std::string(R"({"type":"lock_result","token":1,"ok":true})"));
}

TEST(session_lock_repeated_snapshot_with_same_token_is_ignored)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});

    coordinator.onSnapshotLock(requestedLock(1));
    coordinator.onSnapshotLock(requestedLock(1));
    CHECK_EQ(locker.calls, 1);
    CHECK_EQ(scheduler.pendingCount(), std::size_t{1});

    coordinator.onSessionLocked();
    // A snapshot that repeats the answered token does not lock or report again.
    coordinator.onSnapshotLock(requestedLock(1));
    CHECK_EQ(locker.calls, 1);
    CHECK_EQ(submitted.size(), std::size_t{1});
}

TEST(session_lock_reports_ok_true_when_locked_within_window)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});

    coordinator.onSnapshotLock(requestedLock(2));
    scheduler.advance(std::chrono::milliseconds(2999));
    coordinator.onSessionLocked();
    CHECK_EQ(resultAt(submitted, 0), std::string(R"({"type":"lock_result","token":2,"ok":true})"));
    CHECK_EQ(submitted.size(), std::size_t{1});
    // The result closes the window, so the timeout no longer applies.
    CHECK_EQ(scheduler.pendingCount(), std::size_t{0});
    scheduler.advance(std::chrono::milliseconds(10000));
    CHECK_EQ(submitted.size(), std::size_t{1});
}

TEST(session_lock_reports_ok_false_on_timeout)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});

    coordinator.onSnapshotLock(requestedLock(3));
    scheduler.advance(std::chrono::milliseconds(2999));
    CHECK_EQ(submitted.size(), std::size_t{0});
    scheduler.advance(std::chrono::milliseconds(1));
    CHECK_EQ(resultAt(submitted, 0),
             std::string(R"({"type":"lock_result","token":3,"ok":false,"error":"not_confirmed"})"));
    CHECK_EQ(submitted.size(), std::size_t{1});

    // Deliberate: a session lock that arrives after the timeout is not reported as ok:true. The token
    // already has its one result (not_confirmed), and a second result for the same token would contradict it.
    coordinator.onSessionLocked();
    CHECK_EQ(submitted.size(), std::size_t{1});
}

TEST(session_lock_zero_return_reports_unavailable_at_once)
{
    FakeLocker locker;
    locker.answer = false;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});

    coordinator.onSnapshotLock(requestedLock(4));
    CHECK_EQ(locker.calls, 1);
    CHECK_EQ(resultAt(submitted, 0),
             std::string(R"({"type":"lock_result","token":4,"ok":false,"error":"unavailable"})"));
    CHECK_EQ(submitted.size(), std::size_t{1});
    // No confirmation is awaited, so no timer remains.
    CHECK_EQ(scheduler.pendingCount(), std::size_t{0});

    // A later session lock event changes nothing, because the request already has its one result.
    coordinator.onSessionLocked();
    CHECK_EQ(submitted.size(), std::size_t{1});
}

TEST(session_lock_new_token_locks_again)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});

    coordinator.onSnapshotLock(requestedLock(5));
    coordinator.onSessionLocked();
    CHECK_EQ(locker.calls, 1);

    coordinator.onSnapshotLock(requestedLock(6));
    CHECK_EQ(locker.calls, 2);
    coordinator.onSessionLocked();

    CHECK_EQ(resultAt(submitted, 0), std::string(R"({"type":"lock_result","token":5,"ok":true})"));
    CHECK_EQ(resultAt(submitted, 1), std::string(R"({"type":"lock_result","token":6,"ok":true})"));
    CHECK_EQ(submitted.size(), std::size_t{2});
}

TEST(session_lock_new_token_supersedes_a_pending_request)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});

    coordinator.onSnapshotLock(requestedLock(9));
    coordinator.onSnapshotLock(requestedLock(10));
    CHECK_EQ(locker.calls, 2);
    // Token 9 is superseded while it awaits its result, so it gets not_confirmed before token 10 is armed.
    CHECK_EQ(resultAt(submitted, 0),
             std::string(R"({"type":"lock_result","token":9,"ok":false,"error":"not_confirmed"})"));
    CHECK_EQ(submitted.size(), std::size_t{1});
    // Only the window of token 10 remains.
    CHECK_EQ(scheduler.pendingCount(), std::size_t{1});

    coordinator.onSessionLocked();
    CHECK_EQ(resultAt(submitted, 1), std::string(R"({"type":"lock_result","token":10,"ok":true})"));
    CHECK_EQ(submitted.size(), std::size_t{2});
    // Each token has had its one result, so no window reports again.
    scheduler.advance(std::chrono::milliseconds(10000));
    CHECK_EQ(submitted.size(), std::size_t{2});
}

TEST(session_lock_superseded_window_is_cancelled_once)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler fake;
    CancelCheckedScheduler scheduler(fake);
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});

    coordinator.onSnapshotLock(requestedLock(21));
    coordinator.onSnapshotLock(requestedLock(22));
    CHECK_EQ(scheduler.scheduled.size(), std::size_t{2});
    // The window of token 21 is cancelled by its own id; the window of token 22 is still armed.
    CHECK_EQ(scheduler.cancelled.size(), std::size_t{1});
    if (scheduler.scheduled.size() == 2 && scheduler.cancelled.size() == 1) {
        CHECK_EQ(scheduler.cancelled[0], scheduler.scheduled[0]);
    }
    CHECK_EQ(fake.pendingCount(), std::size_t{1});
    CHECK_EQ(submitted.size(), std::size_t{1});

    // Token 22 times out. Its window fires from its own callback, which is not cancelled.
    fake.advance(std::chrono::milliseconds(3000));
    CHECK_EQ(submitted.size(), std::size_t{2});
    CHECK_EQ(resultAt(submitted, 1),
             std::string(R"({"type":"lock_result","token":22,"ok":false,"error":"not_confirmed"})"));
    CHECK_EQ(scheduler.cancelled.size(), std::size_t{1});
}

TEST(session_lock_repeated_token_after_timeout_does_not_lock_again)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});

    coordinator.onSnapshotLock(requestedLock(23));
    scheduler.advance(std::chrono::milliseconds(3000));
    CHECK_EQ(resultAt(submitted, 0),
             std::string(R"({"type":"lock_result","token":23,"ok":false,"error":"not_confirmed"})"));
    CHECK_EQ(submitted.size(), std::size_t{1});

    // The core keeps sending the same snapshot after the timeout. The token is never locked twice.
    coordinator.onSnapshotLock(requestedLock(23));
    coordinator.onSnapshotLock(requestedLock(23));
    CHECK_EQ(locker.calls, 1);
    CHECK_EQ(scheduler.pendingCount(), std::size_t{0});
    CHECK_EQ(submitted.size(), std::size_t{1});

    // The late session lock is not reported either (see session_lock_reports_ok_false_on_timeout).
    coordinator.onSessionLocked();
    CHECK_EQ(submitted.size(), std::size_t{1});
}

TEST(session_lock_timer_creation_failure_reports_not_confirmed_at_once)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    RefusingScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});

    coordinator.onSnapshotLock(requestedLock(24));
    CHECK_EQ(locker.calls, 1);
    CHECK_EQ(scheduler.attempts, 1);
    // Without a timer the request could never time out, so it is reported at once.
    CHECK_EQ(resultAt(submitted, 0),
             std::string(R"({"type":"lock_result","token":24,"ok":false,"error":"not_confirmed"})"));
    CHECK_EQ(submitted.size(), std::size_t{1});
    // The invalid timer id is never cancelled.
    CHECK_EQ(scheduler.cancelled.size(), std::size_t{0});

    // The request already has its one result, so a session lock event adds nothing.
    coordinator.onSessionLocked();
    CHECK_EQ(submitted.size(), std::size_t{1});
}

TEST(session_lock_unknown_stage_never_locks)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});

    // Stages the shell does not know, including case variants and an empty stage, never lock, even with a token.
    LockSnapshot upcoming = requestedLock(25);
    upcoming.stage = "requesting";
    LockSnapshot upper = requestedLock(26);
    upper.stage = "REQUESTED";
    LockSnapshot empty = requestedLock(27);
    empty.stage = "";

    const std::vector<LockSnapshot> unknown = {upcoming, upper, empty};
    for (const LockSnapshot& lock : unknown) {
        coordinator.onSnapshotLock(lock);
    }
    CHECK_EQ(locker.calls, 0);
    CHECK_EQ(starter.calls, 0);
    CHECK_EQ(submitted.size(), std::size_t{0});
    CHECK_EQ(scheduler.pendingCount(), std::size_t{0});
}

TEST(session_lock_other_stages_and_unflagged_requests_never_lock)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});

    LockSnapshot idle;
    LockSnapshot armed;
    armed.enabled = true;
    armed.stage = "armed";
    LockSnapshot locked = requestedLock(2);
    locked.stage = "locked";
    LockSnapshot failed = requestedLock(3);
    failed.stage = "failed";
    LockSnapshot unflagged = requestedLock(4);
    unflagged.requested = false;
    LockSnapshot tokenless = requestedLock(5);
    tokenless.token.reset();

    const std::vector<LockSnapshot> others = {idle, armed, locked, failed, unflagged, tokenless};
    for (const LockSnapshot& lock : others) {
        coordinator.onSnapshotLock(lock);
    }
    CHECK_EQ(locker.calls, 0);
    CHECK_EQ(starter.calls, 0);
    CHECK_EQ(submitted.size(), std::size_t{0});
    CHECK_EQ(scheduler.pendingCount(), std::size_t{0});
}

TEST(session_lock_event_during_the_call_reports_ok_true)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});
    locker.onLock = [&coordinator] { coordinator.onSessionLocked(); };

    coordinator.onSnapshotLock(requestedLock(7));
    CHECK_EQ(locker.calls, 1);
    CHECK_EQ(resultAt(submitted, 0), std::string(R"({"type":"lock_result","token":7,"ok":true})"));
    CHECK_EQ(submitted.size(), std::size_t{1});
    // The request was answered during the call, so no confirmation window was armed.
    CHECK_EQ(scheduler.pendingCount(), std::size_t{0});
}

TEST(session_lock_destruction_cancels_the_pending_window)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    {
        LockCoordinator coordinator(locker, starter, probe, scheduler,
                                    [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});
        coordinator.onSnapshotLock(requestedLock(8));
        CHECK_EQ(scheduler.pendingCount(), std::size_t{1});
    }
    CHECK_EQ(scheduler.pendingCount(), std::size_t{0});
    scheduler.advance(std::chrono::milliseconds(5000));
    CHECK_EQ(submitted.size(), std::size_t{0});
}

TEST(session_lock_destruction_waits_for_a_blocked_result)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::atomic<bool> entered{false};
    std::atomic<bool> release{false};
    std::atomic<bool> destroyed{false};
    std::atomic<int> delivered{0};
    // The sink blocks until the test releases it, as a slow submit would. The atomics it uses are
    // declared before the coordinator, so they outlive it.
    std::unique_ptr<LockCoordinator> coordinator = std::make_unique<LockCoordinator>(
        locker, starter, probe, scheduler,
        [&entered, &release, &delivered](const std::string&) {
            entered.store(true);
            while (!release.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            delivered.fetch_add(1);
        },
        [] {});

    coordinator->onSnapshotLock(requestedLock(28));
    std::thread resolver([&coordinator] { coordinator->onSessionLocked(); });
    const bool sinkEntered = waitUntilTrue([&entered] { return entered.load(); }, std::chrono::milliseconds(2000));
    CHECK(sinkEntered);

    std::thread closer([&coordinator, &destroyed] {
        coordinator.reset();
        destroyed.store(true);
    });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    // The destructor waits for the blocked result, so it cannot have finished.
    CHECK(!destroyed.load());

    release.store(true);
    resolver.join();
    closer.join();
    CHECK(destroyed.load());
    // The result was submitted exactly once, and before the destructor returned.
    CHECK_EQ(delivered.load(), 1);
}

TEST(session_lock_threadpool_race_reports_one_result_per_request)
{
    // Declared before the coordinators, so it outlives every timer they arm.
    telaviva::ThreadpoolScheduler scheduler;
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    for (uint64_t token = 1; token <= 200; ++token) {
        // Windows of 5, 10, 15 and 20 ms. The session lock arrives from 1 ms before to 1 ms after the window.
        const std::chrono::milliseconds window(5 + static_cast<long long>(token % 4) * 5);
        const std::chrono::microseconds offset(static_cast<long long>(token % 5) * 500 - 1000);
        ResultLog results;
        {
            LockCoordinator coordinator(locker, starter, probe, scheduler,
                                        [&results](const std::string& json) { results.add(json); }, [] {}, window);
            coordinator.onSnapshotLock(requestedLock(token));
            std::this_thread::sleep_for(std::chrono::duration_cast<std::chrono::microseconds>(window) + offset);
            coordinator.onSessionLocked();
        }
        // Whichever side wins, one result is reported. The session path cancels a window it still owns,
        // and a timeout that won is in flight, so the destructor waits for it. The log is final here.
        const std::vector<std::string> items = results.items();
        CHECK_EQ(items.size(), std::size_t{1});
        if (items.size() == 1) {
            CHECK(items[0].find("\"token\":" + std::to_string(token) + ",") != std::string::npos);
        }
    }
}

TEST(session_lock_screensaver_action_starts_the_saver_and_not_the_locker)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});

    coordinator.onSnapshotLock(requestedScreensaver(30));
    CHECK_EQ(starter.calls, 1);
    CHECK_EQ(locker.calls, 0);
    // The request waits for its probe, so nothing is reported yet and the window and the first probe are armed.
    CHECK_EQ(submitted.size(), std::size_t{0});
    CHECK_EQ(scheduler.pendingCount(), std::size_t{2});
}

TEST(session_lock_probe_confirmation_publishes_the_saver_before_the_result)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    // Records the order: the host's publication of the running screensaver, then the lock_result.
    std::vector<std::string> events;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&events](const std::string& json) { events.push_back(compact(json)); },
                                [&events] { events.push_back("saver"); });

    coordinator.onSnapshotLock(requestedScreensaver(31));
    // The probe at 250 ms sees no screensaver. It turns true just before the probe at 500 ms, which confirms.
    probe.answer = false;
    scheduler.advance(std::chrono::milliseconds(499));
    CHECK_EQ(probe.calls, 1);
    CHECK_EQ(events.size(), std::size_t{0});
    probe.answer = true;
    scheduler.advance(std::chrono::milliseconds(1));
    CHECK_EQ(probe.calls, 2);
    CHECK_EQ(events.size(), std::size_t{2});
    if (events.size() == 2) {
        CHECK_EQ(events[0], std::string("saver"));
        CHECK_EQ(events[1], std::string(R"({"type":"lock_result","token":31,"ok":true})"));
    }
    // The confirmation closes the window and the probe chain.
    CHECK_EQ(scheduler.pendingCount(), std::size_t{0});
    scheduler.advance(std::chrono::milliseconds(10000));
    CHECK_EQ(probe.calls, 2);
    CHECK_EQ(events.size(), std::size_t{2});
}

TEST(session_lock_screensaver_not_running_within_window_reports_not_confirmed)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    int confirmations = 0;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); },
                                [&confirmations] { ++confirmations; });

    coordinator.onSnapshotLock(requestedScreensaver(32));
    // The probe runs every 250 ms until the window ends: 11 probes before 3000 ms.
    scheduler.advance(std::chrono::milliseconds(2999));
    CHECK_EQ(submitted.size(), std::size_t{0});
    CHECK_EQ(probe.calls, 11);
    scheduler.advance(std::chrono::milliseconds(1));
    CHECK_EQ(resultAt(submitted, 0),
             std::string(R"({"type":"lock_result","token":32,"ok":false,"error":"not_confirmed"})"));
    CHECK_EQ(submitted.size(), std::size_t{1});
    CHECK_EQ(confirmations, 0);
    // The window and the probe chain are both gone.
    CHECK_EQ(scheduler.pendingCount(), std::size_t{0});
    scheduler.advance(std::chrono::milliseconds(10000));
    CHECK_EQ(probe.calls, 11);
    CHECK_EQ(submitted.size(), std::size_t{1});
}

TEST(session_lock_screensaver_unavailable_reports_at_once)
{
    FakeLocker locker;
    FakeStarter starter;
    starter.answer = telaviva::SaverStart::Unavailable;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});

    coordinator.onSnapshotLock(requestedScreensaver(33));
    CHECK_EQ(starter.calls, 1);
    CHECK_EQ(resultAt(submitted, 0),
             std::string(R"({"type":"lock_result","token":33,"ok":false,"error":"unavailable"})"));
    CHECK_EQ(submitted.size(), std::size_t{1});
    // Nothing started, so no window or probe remains and the probe is never read.
    CHECK_EQ(scheduler.pendingCount(), std::size_t{0});
    scheduler.advance(std::chrono::milliseconds(5000));
    CHECK_EQ(probe.calls, 0);
    CHECK_EQ(submitted.size(), std::size_t{1});
}

TEST(session_lock_screensaver_new_token_supersedes_the_old_saver_request)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    int confirmations = 0;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); },
                                [&confirmations] { ++confirmations; });

    coordinator.onSnapshotLock(requestedScreensaver(34));
    coordinator.onSnapshotLock(requestedScreensaver(35));
    CHECK_EQ(starter.calls, 2);
    // Token 34 is superseded while it awaits its probe, so it gets not_confirmed once, before token 35 is armed.
    CHECK_EQ(submitted.size(), std::size_t{1});
    CHECK_EQ(resultAt(submitted, 0),
             std::string(R"({"type":"lock_result","token":34,"ok":false,"error":"not_confirmed"})"));
    // Only the window and the probe of token 35 remain.
    CHECK_EQ(scheduler.pendingCount(), std::size_t{2});

    // Token 35 is confirmed by its own probe. The superseded token 34 is never probed or reported again.
    probe.answer = true;
    scheduler.advance(std::chrono::milliseconds(250));
    CHECK_EQ(probe.calls, 1);
    CHECK_EQ(confirmations, 1);
    CHECK_EQ(submitted.size(), std::size_t{2});
    CHECK_EQ(resultAt(submitted, 1), std::string(R"({"type":"lock_result","token":35,"ok":true})"));
    scheduler.advance(std::chrono::milliseconds(10000));
    CHECK_EQ(submitted.size(), std::size_t{2});
    CHECK_EQ(confirmations, 1);
}

TEST(session_lock_screensaver_repeated_token_is_ignored)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});

    coordinator.onSnapshotLock(requestedScreensaver(36));
    coordinator.onSnapshotLock(requestedScreensaver(36));
    CHECK_EQ(starter.calls, 1);
    CHECK_EQ(scheduler.pendingCount(), std::size_t{2});

    probe.answer = true;
    scheduler.advance(std::chrono::milliseconds(250));
    CHECK_EQ(resultAt(submitted, 0), std::string(R"({"type":"lock_result","token":36,"ok":true})"));
    CHECK_EQ(submitted.size(), std::size_t{1});

    // The core keeps sending the same snapshot after the confirmation. The token starts nothing again.
    coordinator.onSnapshotLock(requestedScreensaver(36));
    CHECK_EQ(starter.calls, 1);
    CHECK_EQ(submitted.size(), std::size_t{1});
}

TEST(session_lock_lock_and_empty_action_behave_as_before)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});

    LockSnapshot explicitLock = requestedLock(37);
    explicitLock.action = "lock";
    LockSnapshot noAction = requestedLock(38);
    noAction.action.clear();

    coordinator.onSnapshotLock(explicitLock);
    coordinator.onSessionLocked();
    coordinator.onSnapshotLock(noAction);
    coordinator.onSessionLocked();

    CHECK_EQ(locker.calls, 2);
    CHECK_EQ(starter.calls, 0);
    CHECK_EQ(probe.calls, 0);
    CHECK_EQ(resultAt(submitted, 0), std::string(R"({"type":"lock_result","token":37,"ok":true})"));
    CHECK_EQ(resultAt(submitted, 1), std::string(R"({"type":"lock_result","token":38,"ok":true})"));
    CHECK_EQ(submitted.size(), std::size_t{2});
}

TEST(session_lock_session_lock_event_does_not_confirm_a_saver_request)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, starter, probe, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});

    coordinator.onSnapshotLock(requestedScreensaver(39));
    // The session lock is not the screensaver starting, so the request keeps waiting for its probe.
    coordinator.onSessionLocked();
    CHECK_EQ(submitted.size(), std::size_t{0});
    CHECK_EQ(locker.calls, 0);
    CHECK_EQ(scheduler.pendingCount(), std::size_t{2});
}

TEST(session_lock_destruction_cancels_the_saver_probe)
{
    FakeLocker locker;
    FakeStarter starter;
    ScriptedProbe probe;
    FakeScheduler fake;
    CancelCheckedScheduler scheduler(fake);
    std::vector<std::string> submitted;
    {
        LockCoordinator coordinator(locker, starter, probe, scheduler,
                                    [&submitted](const std::string& json) { submitted.push_back(json); }, [] {});
        coordinator.onSnapshotLock(requestedScreensaver(40));
        CHECK_EQ(scheduler.scheduled.size(), std::size_t{2});
    }
    // Both the window and the probe are cancelled by their own ids, and none remains.
    CHECK_EQ(scheduler.cancelled.size(), std::size_t{2});
    if (scheduler.scheduled.size() == 2 && scheduler.cancelled.size() == 2) {
        CHECK_EQ(scheduler.cancelled[0], scheduler.scheduled[0]);
        CHECK_EQ(scheduler.cancelled[1], scheduler.scheduled[1]);
    }
    CHECK_EQ(fake.pendingCount(), std::size_t{0});
    fake.advance(std::chrono::milliseconds(5000));
    CHECK_EQ(probe.calls, 0);
    CHECK_EQ(submitted.size(), std::size_t{0});
}
