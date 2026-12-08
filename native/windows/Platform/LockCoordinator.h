#pragma once
// Turns a lock request from the snapshot into at most one session lock per token, and reports
// each outcome as a lock_result command. The host forwards WTS_SESSION_LOCK to onSessionLocked;
// a lock confirmed within the confirmation window (3 s by default) is ok:true, otherwise the timeout
// reports ok:false with the error not_confirmed. The locker is behind ISessionLocker and the window
// behind IScheduler, so this header does not depend on windows.h.
#include "JsonCodec.h"
#include "Scheduler.h"
#include "SessionLocker.h"

#include <chrono>
#include <functional>
#include <memory>
#include <string>

namespace telaviva {

// Receives each lock_result command as compact JSON, to be submitted to the core. It may run on
// the UI thread or, for a timeout, on a scheduler thread, so the host must make it thread-safe.
using LockResultSink = std::function<void(const std::string& commandJson)>;

class LockCoordinator {
public:
    // confirmWindow is how long the shell has to confirm a requested lock (contracts.md, lock on
    // absence). The default is 3 s; tests pass a shorter window.
    LockCoordinator(ISessionLocker& locker, IScheduler& scheduler, LockResultSink submit,
                    std::chrono::milliseconds confirmWindow = std::chrono::milliseconds{3000});
    // Cancels a pending confirmation timer and waits for a result that another thread is submitting,
    // so no result follows destruction. Must not be called from inside the sink, and the sink must
    // not wait for the thread that destroys the coordinator.
    ~LockCoordinator();

    LockCoordinator(const LockCoordinator&) = delete;
    LockCoordinator& operator=(const LockCoordinator&) = delete;

    // Locks only for stage "requested" with requested true and a token. A token already handled
    // is ignored, so a repeated snapshot does not lock twice. A new token supersedes a request that
    // still awaits its result, and the superseded token is reported as not_confirmed.
    // Call with each snapshot's lock block.
    void onSnapshotLock(const LockSnapshot& lock);

    // Called on WTS_SESSION_LOCK. Reports ok:true when a request is still waiting for confirmation.
    void onSessionLocked();

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

}  // namespace telaviva
