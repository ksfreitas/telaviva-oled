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

namespace {

// The timer that calls in, if any. A timer that calls in has already fired, so it is not cancelled from its own
// callback. None means the result does not come from a timer.
enum class Firing { None, Window, Poll };

}  // namespace

struct LockCoordinator::Impl {
    Impl(ISessionLocker& lockerRef, IScreensaverStarter& starterRef, IScreensaverProbe& probeRef,
         IScheduler& schedulerRef, LockResultSink sink, std::function<void()> saverConfirmed,
         std::chrono::milliseconds window, std::chrono::milliseconds interval)
        : locker(lockerRef), starter(starterRef), probe(probeRef), scheduler(schedulerRef), submit(std::move(sink)),
          onSaverConfirmed(std::move(saverConfirmed)), confirmWindow(window), pollInterval(interval)
    {
    }

    // Takes the request for token, as a lock (screensaver false) or a screensaver request. A request still awaiting
    // its result is superseded: it is reported as not_confirmed before the new token is armed. Returns false when
    // the token is ignored, because it is a repeat or the coordinator is closed.
    bool beginRequest(uint64_t token, bool screensaver);
    // Locks the session for token and arms the confirmation window.
    void requestLock(uint64_t token);
    // Starts the screensaver for token, then arms the confirmation window and the first probe.
    void requestScreensaver(uint64_t token);
    // Arms the confirmation window for token and keeps it while the request still awaits. A window that cannot be
    // created reports not_confirmed at once.
    void armWindow(uint64_t token);
    // Arms the next probe of the screensaver request for token. Only the newest arm is kept, so an older arm that
    // raced a newer one is cancelled. A probe that cannot be armed reports not_confirmed, with fired naming the timer
    // that is calling in.
    void armPoll(uint64_t token, Firing fired);
    // One probe of the screensaver request for token, from the poll armed with serial. A running screensaver is
    // published through onSaverConfirmed and then confirmed; otherwise the next probe is armed.
    void pollSaver(uint64_t token, uint64_t serial);
    // Reports the single outcome for token. fired names the timer that is calling in, if any.
    void resolve(uint64_t token, bool ok, std::optional<std::string> error, Firing fired);
    // Reports ok:true for the lock request that awaits a result, if there is one.
    void sessionLocked();
    // Takes the one result for token when token is the current request, still awaiting, and the
    // coordinator is open. On true the caller owes exactly one deliver() for token. Requires mutex.
    bool claimLocked(uint64_t token, TimerId& window, TimerId& poll);
    // Cancels the valid timers other than the one calling in, submits the result, then releases the in-flight
    // count that claimLocked took. Must be called without mutex.
    void deliver(uint64_t token, bool ok, const std::optional<std::string>& error, TimerId window, TimerId poll,
                 Firing fired);
    // Drops one in-flight count and wakes shutdown when none is left. Must be called without mutex.
    void releaseInFlight();
    // Closes the coordinator, cancels its timers and waits for results and probes being run. Called from the destructor.
    void shutdown();

    ISessionLocker& locker;
    IScreensaverStarter& starter;
    IScreensaverProbe& probe;
    IScheduler& scheduler;
    LockResultSink submit;
    std::function<void()> onSaverConfirmed;
    std::chrono::milliseconds confirmWindow;
    std::chrono::milliseconds pollInterval;
    // Timer callbacks lock this to reach the state without keeping it alive.
    std::weak_ptr<Impl> self;

    // Guards the fields below. No locker, starter, probe, scheduler, onSaverConfirmed or submit call is made while it
    // is held. A call is made after the state has been changed, and the state is checked again when the mutex is
    // taken for the next step, so a result or timer that raced in between is dropped.
    std::mutex mutex;
    // Signalled when inFlight drops to zero, for shutdown.
    std::condition_variable idle;
    // The last token acted on. A repeat of it is ignored.
    std::optional<uint64_t> lastToken;
    // True while lastToken waits for its one result.
    bool awaiting = false;
    // True when lastToken is a screensaver request, which only its probe confirms.
    bool awaitingScreensaver = false;
    TimerId timerId = kInvalidTimerId;
    // The next probe of a screensaver request. Cancelled together with the window.
    TimerId pollTimerId = kInvalidTimerId;
    // Counts the probes armed. A probe whose serial is no longer the newest does nothing, so a racing arm cannot
    // leave a second probe chain running.
    uint64_t pollSerial = 0;
    // Set by shutdown. A closed coordinator arms no timer and submits no result.
    bool closed = false;
    // Results claimed, and probes running, that have not finished. shutdown waits until it is zero.
    int inFlight = 0;
};

bool LockCoordinator::Impl::claimLocked(uint64_t token, TimerId& window, TimerId& poll)
{
    if (closed || !awaiting || !lastToken || *lastToken != token) {
        return false;
    }
    awaiting = false;
    window = timerId;
    timerId = kInvalidTimerId;
    poll = pollTimerId;
    pollTimerId = kInvalidTimerId;
    ++inFlight;
    return true;
}

void LockCoordinator::Impl::releaseInFlight()
{
    std::lock_guard<std::mutex> guard(mutex);
    if (--inFlight == 0) {
        idle.notify_all();
    }
}

void LockCoordinator::Impl::deliver(uint64_t token, bool ok, const std::optional<std::string>& error, TimerId window,
                                    TimerId poll, Firing fired)
{
    // Releases the in-flight count on every path, so a throwing sink cannot leave shutdown waiting.
    struct InFlightRelease {
        Impl& owner;
        ~InFlightRelease() { owner.releaseInFlight(); }
    };
    const InFlightRelease release{*this};

    // A timer that is calling in has already fired, so there is nothing to cancel for it.
    if (window != kInvalidTimerId && fired != Firing::Window) {
        scheduler.cancel(window);
    }
    if (poll != kInvalidTimerId && fired != Firing::Poll) {
        scheduler.cancel(poll);
    }
    submit(buildLockResult(token, ok, error));
}

bool LockCoordinator::Impl::beginRequest(uint64_t token, bool screensaver)
{
    std::optional<uint64_t> superseded;
    TimerId supersededWindow = kInvalidTimerId;
    TimerId supersededPoll = kInvalidTimerId;
    {
        std::lock_guard<std::mutex> guard(mutex);
        if (closed || (lastToken && *lastToken == token)) {
            return false;
        }
        if (awaiting && lastToken) {
            // Each token gets exactly one result, so the request being replaced is settled now. Its window and
            // probe are cancelled with it, and it is reported before the new token is armed.
            superseded = lastToken;
            claimLocked(*lastToken, supersededWindow, supersededPoll);
        }
        lastToken = token;
        awaiting = true;
        awaitingScreensaver = screensaver;
    }
    if (superseded) {
        deliver(*superseded, false, std::string("not_confirmed"), supersededWindow, supersededPoll, Firing::None);
    }
    return true;
}

void LockCoordinator::Impl::requestLock(uint64_t token)
{
    if (!beginRequest(token, false)) {
        return;
    }

    if (!locker.lock()) {
        resolve(token, false, std::string("unavailable"), Firing::None);
        return;
    }

    {
        std::lock_guard<std::mutex> guard(mutex);
        // The request may already be answered, for example by a session lock reported during the call.
        if (closed || !awaiting || !lastToken || *lastToken != token) {
            return;
        }
    }

    armWindow(token);
}

void LockCoordinator::Impl::requestScreensaver(uint64_t token)
{
    if (!beginRequest(token, true)) {
        return;
    }

    // The start call is made outside the mutex, as the locker call is.
    if (starter.start() == SaverStart::Unavailable) {
        resolve(token, false, std::string("unavailable"), Firing::None);
        return;
    }

    {
        std::lock_guard<std::mutex> guard(mutex);
        // The request may already be answered or superseded during the call.
        if (closed || !awaiting || !lastToken || *lastToken != token) {
            return;
        }
    }

    // The window is armed as for a lock. The first probe follows after one poll interval; the window still ends the
    // request if no probe confirms it.
    armWindow(token);
    armPoll(token, Firing::None);
}

void LockCoordinator::Impl::armWindow(uint64_t token)
{
    // The timer is created outside the mutex: the scheduler may run the callback before it returns, and the callback
    // takes the mutex.
    std::weak_ptr<Impl> owner = self;
    const TimerId armed = scheduler.scheduleOnce(confirmWindow, std::chrono::milliseconds{0}, [owner, token] {
        if (std::shared_ptr<Impl> alive = owner.lock()) {
            alive->resolve(token, false, std::string("not_confirmed"), Firing::Window);
        }
    });
    if (armed == kInvalidTimerId) {
        // Without a timer the request could never time out, so it is reported as not confirmed now.
        resolve(token, false, std::string("not_confirmed"), Firing::None);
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
        // The request was answered, superseded or closed while its timer was being created, so the timer is
        // dropped. The timer may already have run; cancel then waits for that callback to return.
        scheduler.cancel(armed);
    }
}

void LockCoordinator::Impl::armPoll(uint64_t token, Firing fired)
{
    uint64_t serial = 0;
    {
        std::lock_guard<std::mutex> guard(mutex);
        if (closed || !awaiting || !lastToken || *lastToken != token) {
            return;
        }
        serial = ++pollSerial;
    }

    std::weak_ptr<Impl> owner = self;
    const TimerId armed = scheduler.scheduleOnce(pollInterval, std::chrono::milliseconds{0}, [owner, token, serial] {
        if (std::shared_ptr<Impl> alive = owner.lock()) {
            alive->pollSaver(token, serial);
        }
    });
    if (armed == kInvalidTimerId) {
        // Without a probe the confirmation can never be seen, so the request is reported as not confirmed now.
        resolve(token, false, std::string("not_confirmed"), fired);
        return;
    }

    bool kept = false;
    {
        std::lock_guard<std::mutex> guard(mutex);
        if (!closed && awaiting && lastToken && *lastToken == token && serial == pollSerial) {
            pollTimerId = armed;
            kept = true;
        }
    }
    if (!kept) {
        scheduler.cancel(armed);
    }
}

void LockCoordinator::Impl::pollSaver(uint64_t token, uint64_t serial)
{
    {
        std::lock_guard<std::mutex> guard(mutex);
        // A probe from an older arm, or for a request that is no longer current, does nothing. Otherwise the probe
        // counts as in flight until it returns, so shutdown waits for the host callback below.
        if (closed || !awaiting || !lastToken || *lastToken != token || serial != pollSerial) {
            return;
        }
        ++inFlight;
    }
    struct PollRelease {
        Impl& owner;
        ~PollRelease() { owner.releaseInFlight(); }
    };
    const PollRelease release{*this};

    // The probe is read outside the mutex.
    if (probe.isRunning().value_or(false)) {
        // The host publishes the running screensaver to the core first, so the core holds the camera before the result.
        onSaverConfirmed();
        resolve(token, true, std::nullopt, Firing::Poll);
        return;
    }
    armPoll(token, Firing::Poll);
}

void LockCoordinator::Impl::resolve(uint64_t token, bool ok, std::optional<std::string> error, Firing fired)
{
    TimerId window = kInvalidTimerId;
    TimerId poll = kInvalidTimerId;
    {
        std::lock_guard<std::mutex> guard(mutex);
        // One result per token: a repeat, a result for a token that is no longer current, and any result
        // after shutdown are dropped.
        if (!claimLocked(token, window, poll)) {
            return;
        }
    }
    deliver(token, ok, error, window, poll, fired);
}

void LockCoordinator::Impl::sessionLocked()
{
    std::optional<uint64_t> token;
    {
        std::lock_guard<std::mutex> guard(mutex);
        // A screensaver request is confirmed by its probe alone, so the session lock event leaves it waiting.
        if (awaiting && !awaitingScreensaver) {
            token = lastToken;
        }
    }
    if (token) {
        resolve(*token, true, std::nullopt, Firing::None);
    }
}

void LockCoordinator::Impl::shutdown()
{
    TimerId toCancel = kInvalidTimerId;
    TimerId pollToCancel = kInvalidTimerId;
    {
        std::lock_guard<std::mutex> guard(mutex);
        closed = true;
        awaiting = false;
        toCancel = timerId;
        timerId = kInvalidTimerId;
        pollToCancel = pollTimerId;
        pollTimerId = kInvalidTimerId;
    }
    if (toCancel != kInvalidTimerId) {
        // Cancel waits for a callback that is running. That callback finds the coordinator closed and returns.
        scheduler.cancel(toCancel);
    }
    if (pollToCancel != kInvalidTimerId) {
        scheduler.cancel(pollToCancel);
    }
    // A result already claimed, or a probe already running, is finishing on another thread. Wait for it, so no
    // submit or host callback runs once this returns.
    std::unique_lock<std::mutex> guard(mutex);
    idle.wait(guard, [this] { return inFlight == 0; });
}

LockCoordinator::LockCoordinator(ISessionLocker& locker, IScreensaverStarter& starter, IScreensaverProbe& probe,
                                 IScheduler& scheduler, LockResultSink submit, std::function<void()> onSaverConfirmed,
                                 std::chrono::milliseconds confirmWindow, std::chrono::milliseconds pollInterval)
    : impl_(std::make_shared<Impl>(locker, starter, probe, scheduler, std::move(submit), std::move(onSaverConfirmed),
                                   confirmWindow, pollInterval))
{
    impl_->self = impl_;
}

LockCoordinator::~LockCoordinator()
{
    impl_->shutdown();
}

void LockCoordinator::onSnapshotLock(const LockSnapshot& lock)
{
    // Any stage other than requested, and a request without a token, never locks the session or starts the screensaver.
    if (lock.stage != "requested" || !lock.requested || !lock.token) {
        return;
    }
    // The action fixed for the request selects the path. Only "screensaver" starts the screensaver; anything else locks.
    if (lock.action == "screensaver") {
        impl_->requestScreensaver(*lock.token);
        return;
    }
    impl_->requestLock(*lock.token);
}

void LockCoordinator::onSessionLocked()
{
    impl_->sessionLocked();
}

}  // namespace telaviva
