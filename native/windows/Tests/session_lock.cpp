// Tests for the session lock coordinator: one lock per token, the confirmation window and the
// lock_result reports. The locker and the timers are fakes, so no test locks the real session. The
// race test uses the real thread-pool timers, whose callbacks run on pool threads.
#include "TestHarness.h"
#include "Fakes.h"
#include "Platform/JsonCodec.h"
#include "Platform/LockCoordinator.h"
#include "Platform/Scheduler.h"
#include "Platform/SessionLocker.h"

#include <atomic>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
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
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); });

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
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); });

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
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); });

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
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); });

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
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); });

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
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); });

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
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); });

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
    FakeScheduler fake;
    CancelCheckedScheduler scheduler(fake);
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); });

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
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); });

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
    RefusingScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); });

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
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); });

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
    CHECK_EQ(submitted.size(), std::size_t{0});
    CHECK_EQ(scheduler.pendingCount(), std::size_t{0});
}

TEST(session_lock_other_stages_and_unflagged_requests_never_lock)
{
    FakeLocker locker;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); });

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
    CHECK_EQ(submitted.size(), std::size_t{0});
    CHECK_EQ(scheduler.pendingCount(), std::size_t{0});
}

TEST(session_lock_event_during_the_call_reports_ok_true)
{
    FakeLocker locker;
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    LockCoordinator coordinator(locker, scheduler,
                                [&submitted](const std::string& json) { submitted.push_back(json); });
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
    FakeScheduler scheduler;
    std::vector<std::string> submitted;
    {
        LockCoordinator coordinator(locker, scheduler,
                                    [&submitted](const std::string& json) { submitted.push_back(json); });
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
    FakeScheduler scheduler;
    std::atomic<bool> entered{false};
    std::atomic<bool> release{false};
    std::atomic<bool> destroyed{false};
    std::atomic<int> delivered{0};
    // The sink blocks until the test releases it, as a slow submit would. The atomics it uses are
    // declared before the coordinator, so they outlive it.
    std::unique_ptr<LockCoordinator> coordinator = std::make_unique<LockCoordinator>(
        locker, scheduler, [&entered, &release, &delivered](const std::string&) {
            entered.store(true);
            while (!release.load()) {
                std::this_thread::sleep_for(std::chrono::milliseconds(1));
            }
            delivered.fetch_add(1);
        });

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
    for (uint64_t token = 1; token <= 200; ++token) {
        // Windows of 5, 10, 15 and 20 ms. The session lock arrives from 1 ms before to 1 ms after the window.
        const std::chrono::milliseconds window(5 + static_cast<long long>(token % 4) * 5);
        const std::chrono::microseconds offset(static_cast<long long>(token % 5) * 500 - 1000);
        ResultLog results;
        {
            LockCoordinator coordinator(locker, scheduler,
                                        [&results](const std::string& json) { results.add(json); }, window);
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
