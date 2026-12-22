#pragma once
// Turns an absence request from the snapshot into at most one action per token, and reports each outcome as a
// lock_result command. A "lock" request locks the session: the host forwards WTS_SESSION_LOCK to onSessionLocked,
// and a lock confirmed within the confirmation window (3 s by default) is ok:true, otherwise the timeout reports
// ok:false with the error not_confirmed. A "screensaver" request starts the screensaver through IScreensaverStarter
// and is confirmed only by IScreensaverProbe, polled every pollInterval (250 ms by default) inside the same window.
// The host publishes a confirmed screensaver to the core (onSaverConfirmed) before the ok:true is submitted. The
// locker, starter, probe and window are behind interfaces, so this header does not depend on windows.h.
#include "JsonCodec.h"
#include "Scheduler.h"
#include "ScreensaverMonitor.h"
#include "ScreensaverStarter.h"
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
    // confirmWindow is how long the shell has to confirm a requested lock or screensaver (contracts.md, lock on
    // absence). The default is 3 s; tests pass a shorter window. pollInterval is how often a requested screensaver
    // is probed inside that window; the default is 250 ms.
    // onSaverConfirmed runs once for each screensaver request the probe confirms, before its ok:true is submitted.
    // It may run on a scheduler thread; the host publishes the screensaver as active to the core there.
    LockCoordinator(ISessionLocker& locker, IScreensaverStarter& starter, IScreensaverProbe& probe,
                    IScheduler& scheduler, LockResultSink submit, std::function<void()> onSaverConfirmed,
                    std::chrono::milliseconds confirmWindow = std::chrono::milliseconds{3000},
                    std::chrono::milliseconds pollInterval = std::chrono::milliseconds{250});
    // Cancels pending confirmation timers and waits for a result or poll that another thread is running, so no
    // result follows destruction. Must not be called from inside the sink or onSaverConfirmed, and those must
    // not wait for the thread that destroys the coordinator.
    ~LockCoordinator();

    LockCoordinator(const LockCoordinator&) = delete;
    LockCoordinator& operator=(const LockCoordinator&) = delete;

    // Acts only for stage "requested" with requested true and a token. The action selects the path: "screensaver"
    // starts the screensaver, and anything else, including an empty value, locks the session. A token already
    // handled is ignored, so a repeated snapshot does not act twice. A new token supersedes a request that still
    // awaits its result, and the superseded token is reported as not_confirmed.
    // Call with each snapshot's lock block.
    void onSnapshotLock(const LockSnapshot& lock);

    // Called on WTS_SESSION_LOCK. Reports ok:true when a lock request is still waiting for confirmation. A
    // screensaver request is confirmed only by its probe, so this leaves it waiting.
    void onSessionLocked();

private:
    struct Impl;
    std::shared_ptr<Impl> impl_;
};

}  // namespace telaviva
