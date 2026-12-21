// Polls the OS screensaver while the core holds a screensaver absence action, as a backstop to the didstop notification.
// The end is reported once per hold, so a snapshot that still shows the same hold does not restart the poll.

import Foundation

/// Reports the end of the OS screensaver for a screensaver absence hold. The first answer of false from the probe
/// is the end: it is reported once and the poll stops. A nil answer means unknown and never counts as ended.
/// The scheduler is injected; the default is a repeating timer on the main run loop. Main thread only.
final class ScreensaverBackstop {
    /// Starts a repeating tick and returns the closure that stops it.
    typealias Scheduler = (_ interval: TimeInterval, _ tick: @escaping () -> Void) -> (() -> Void)

    /// Seconds between two answers of the running query.
    static let interval: TimeInterval = 1

    private let probe: () -> Bool?
    private let report: () -> Void
    private let schedule: Scheduler
    /// Stops the running tick; nil while no tick runs.
    private var cancelTick: (() -> Void)?
    /// The token of the hold the poll watches; an end found by the poll is reported for this token.
    private var watchedToken: UInt64?
    /// Whether an end was reported, and for which token. A repeated update for that hold never re-arms the poll.
    private var hasReportedEnd = false
    private var reportedToken: UInt64?

    init(probe: @escaping () -> Bool?,
         report: @escaping () -> Void,
         schedule: @escaping Scheduler = ScreensaverBackstop.mainRunLoopTimer) {
        self.probe = probe
        self.report = report
        self.schedule = schedule
    }

    /// A repeating timer on the main run loop, in the common modes so it keeps running while a menu is open.
    static func mainRunLoopTimer(_ interval: TimeInterval, _ tick: @escaping () -> Void) -> () -> Void {
        let timer = Timer(timeInterval: interval, repeats: true) { _ in tick() }
        RunLoop.main.add(timer, forMode: .common)
        return { timer.invalidate() }
    }

    /// Called with every snapshot. A held screensaver starts the poll if none runs; a released hold stops it.
    /// A hold whose end was already reported does not start the poll again, even while the snapshot still shows it.
    func update(lockedByScreensaver: Bool, token: UInt64?) {
        guard lockedByScreensaver else {
            stop()
            return
        }
        if hasReportedEnd && token == reportedToken { return }
        watchedToken = token
        guard cancelTick == nil else { return }
        cancelTick = schedule(ScreensaverBackstop.interval) { [weak self] in self?.tick() }
    }

    /// Stops the poll. The reported end is kept, so a later snapshot of the same hold does not re-arm the poll.
    func stop() {
        let cancel = cancelTick
        cancelTick = nil
        cancel?()
    }

    private func tick() {
        // Only an explicit false is the end; nil (unknown) and true keep the poll running.
        guard probe() == false else { return }
        // The state is set before the report, so a report that calls back into update or stop sees the end as reported.
        hasReportedEnd = true
        reportedToken = watchedToken
        stop()
        report()
    }
}
