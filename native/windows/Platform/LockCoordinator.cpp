#include "LockCoordinator.h"

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>

namespace telaviva {

struct LockCoordinator::Impl {
    Impl(ISessionLocker& lockerRef, IScheduler& schedulerRef, LockResultSink sink,
         std::chrono::milliseconds window)
        : locker(lockerRef), scheduler(schedulerRef), submit(std::move(sink)), confirmWindow(window)
    {
    }

    // Starts the lock for token and arms the confirmation window. A request still awaiting its result
    // is superseded: it is reported as not_confirmed before the new token is armed.
    void requestLock(uint64_t token);
    // Reports the single outcome for token. timerFired is true when the confirmation timer itself
    // is calling in, so it is not cancelled from its own callback.
    void resolve(uint64_t token, bool ok, std::optional<std::string> error, bool timerFired);
    // Reports ok:true for the request that awaits a result, if there is one.
    void sessionLocked();
    // Takes the one result for token when token is the current request, still awaiting, and the
    // coordinator is open. On true the caller owes exactly one deliver() for token. Requires mutex.
    bool claimLocked(uint64_t token, TimerId& timer);
    // Cancels timer when it is valid, submits the result, then releases the in-flight count that
    // claimLocked took. Must be called without mutex.
    void deliver(uint64_t token, bool ok, const std::optional<std::string>& error, TimerId timer);
    // Closes the coordinator, cancels the window and waits for results being submitted. Called from
    // the destructor.
    void shutdown();

    ISessionLocker& locker;
    IScheduler& scheduler;
    LockResultSink submit;
    std::chrono::milliseconds confirmWindow;
    // Timer callbacks lock this to reach the state without keeping it alive.
    std::weak_ptr<Impl> self;

    // Guards the fields below. No locker, scheduler or submit call is made while it is held. A call
    // is made after the state has been changed, and the state is checked again when the mutex is
    // taken for the next step, so a result or timer that raced in between is dropped.
    std::mutex mutex;
    // Signalled when inFlight drops to zero, for shutdown.
    std::condition_variable idle;
    // The last token acted on. A repeat of it is ignored.
    std::optional<uint64_t> lastToken;
    // True while lastToken waits for its one result.
    bool awaiting = false;
    TimerId timerId = kInvalidTimerId;
    // Set by shutdown. A closed coordinator arms no timer and submits no result.
    bool closed = false;
    // Results claimed but not yet submitted. shutdown waits until it is zero.
    int inFlight = 0;
};

bool LockCoordinator::Impl::claimLocked(uint64_t token, TimerId& timer)
{
    if (closed || !awaiting || !lastToken || *lastToken != token) {
        return false;
    }
    awaiting = false;
    timer = timerId;
    timerId = kInvalidTimerId;
    ++inFlight;
    return true;
}

void LockCoordinator::Impl::deliver(uint64_t token, bool ok, const std::optional<std::string>& error, TimerId timer)
{
    // Releases the in-flight count on every path, so a throwing sink cannot leave shutdown waiting.
    struct InFlightRelease {
        Impl& owner;
        ~InFlightRelease()
        {
            std::lock_guard<std::mutex> guard(owner.mutex);
            if (--owner.inFlight == 0) {
                owner.idle.notify_all();
            }
        }
    };
    const InFlightRelease release{*this};

    if (timer != kInvalidTimerId) {
        scheduler.cancel(timer);
    }
    submit(buildLockResult(token, ok, error));
}

void LockCoordinator::Impl::requestLock(uint64_t token)
{
    std::optional<uint64_t> superseded;
    TimerId supersededTimer = kInvalidTimerId;
    {
        std::lock_guard<std::mutex> guard(mutex);
        if (closed || (lastToken && *lastToken == token)) {
            return;
        }
        if (awaiting && lastToken) {
            // Each token gets exactly one result, so the request being replaced is settled now. Its
            // window is cancelled with it, and it is reported before the new token is armed.
            superseded = lastToken;
            claimLocked(*lastToken, supersededTimer);
        }
        lastToken = token;
        awaiting = true;
    }
    if (superseded) {
        deliver(*superseded, false, std::string("not_confirmed"), supersededTimer);
    }

    if (!locker.lock()) {
        resolve(token, false, std::string("unavailable"), false);
        return;
    }

    {
        std::lock_guard<std::mutex> guard(mutex);
        // The request may already be answered, for example by a session lock reported during the call.
        if (closed || !awaiting || !lastToken || *lastToken != token) {
            return;
        }
    }

    // The timer is created outside the mutex: the scheduler may run the callback before it returns,
    // and the callback takes the mutex.
    std::weak_ptr<Impl> owner = self;
    const TimerId armed = scheduler.scheduleOnce(confirmWindow, std::chrono::milliseconds{0}, [owner, token] {
        if (std::shared_ptr<Impl> alive = owner.lock()) {
            alive->resolve(token, false, std::string("not_confirmed"), true);
        }
    });
    if (armed == kInvalidTimerId) {
        // Without a timer the request could never time out, so it is reported as not confirmed now.
        resolve(token, false, std::string("not_confirmed"), false);
        return;
    }

    bool kept = false;
    {
        std::lock_guard<std::mutex> guard(mutex);
        if (!closed && awaiting && lastToken && *lastToken == token) {
            timerId = armed;
            kept = true;
        }
    }
    if (!kept) {
        // The request was answered, superseded or closed while its timer was being created, so the timer
        // is dropped. The timer may already have run; cancel then waits for that callback to return.
        scheduler.cancel(armed);
    }
}

void LockCoordinator::Impl::resolve(uint64_t token, bool ok, std::optional<std::string> error, bool timerFired)
{
    TimerId toCancel = kInvalidTimerId;
    {
        std::lock_guard<std::mutex> guard(mutex);
        // One result per token: a repeat, a result for a token that is no longer current, and any result
        // after shutdown are dropped.
        if (!claimLocked(token, toCancel)) {
            return;
        }
    }
    // A timer that is calling in has already fired, so there is nothing to cancel.
    deliver(token, ok, error, timerFired ? kInvalidTimerId : toCancel);
}

void LockCoordinator::Impl::sessionLocked()
{
    std::optional<uint64_t> token;
    {
        std::lock_guard<std::mutex> guard(mutex);
        if (awaiting) {
            token = lastToken;
        }
    }
    if (token) {
        resolve(*token, true, std::nullopt, false);
    }
}

void LockCoordinator::Impl::shutdown()
{
    TimerId toCancel = kInvalidTimerId;
    {
        std::lock_guard<std::mutex> guard(mutex);
        closed = true;
        awaiting = false;
        toCancel = timerId;
        timerId = kInvalidTimerId;
    }
    if (toCancel != kInvalidTimerId) {
        // Cancel waits for a callback that is running. That callback finds the coordinator closed and returns.
        scheduler.cancel(toCancel);
    }
    // A result already claimed is being submitted on another thread. Wait for it, so no submit runs
    // once this returns.
    std::unique_lock<std::mutex> guard(mutex);
    idle.wait(guard, [this] { return inFlight == 0; });
}

LockCoordinator::LockCoordinator(ISessionLocker& locker, IScheduler& scheduler, LockResultSink submit,
                                 std::chrono::milliseconds confirmWindow)
    : impl_(std::make_shared<Impl>(locker, scheduler, std::move(submit), confirmWindow))
{
    impl_->self = impl_;
}

LockCoordinator::~LockCoordinator()
{
    impl_->shutdown();
}

void LockCoordinator::onSnapshotLock(const LockSnapshot& lock)
{
    // Any stage other than requested, and a request without a token, never locks the session.
    if (lock.stage != "requested" || !lock.requested || !lock.token) {
        return;
    }
    impl_->requestLock(*lock.token);
}

void LockCoordinator::onSessionLocked()
{
    impl_->sessionLocked();
}

}  // namespace telaviva
