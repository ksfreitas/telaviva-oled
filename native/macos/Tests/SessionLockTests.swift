import Foundation

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else { fatalError("SessionLockTests: \(message)") }
}

/// Lets the main run loop turn so completions delivered on the main queue can run.
private func pump(_ seconds: TimeInterval = 0.3) {
    RunLoop.main.run(until: Date().addingTimeInterval(seconds))
}

/// Pumps the main run loop until the condition holds or the timeout elapses.
private func waitUntil(timeout: TimeInterval, _ condition: () -> Bool) {
    let deadline = Date().addingTimeInterval(timeout)
    while !condition() && Date() < deadline {
        pump(0.05)
    }
}

private struct Submission: Equatable {
    let token: UInt64
    let ok: Bool
    let error: String?
}

private final class CoordinatorRecorder {
    var submissions: [Submission] = []
    var logs: [String] = []
}

/// Records calls to `lockNow`. When `outcome` is set, each call completes synchronously with it;
/// otherwise the completion stays pending until the test completes the oldest call.
private final class FakeLocker: SessionLocking {
    var outcome: LockOutcome?
    private(set) var calls = 0
    private var pending: [(LockOutcome) -> Void] = []

    func lockNow(completion: @escaping (LockOutcome) -> Void) {
        calls += 1
        if let outcome = outcome {
            completion(outcome)
        } else {
            pending.append(completion)
        }
    }

    /// Completes the oldest pending call with the given outcome.
    func completeOldest(with outcome: LockOutcome) {
        guard !pending.isEmpty else { return }
        let completion = pending.removeFirst()
        completion(outcome)
    }
}

/// Records calls to `startNow`. When `outcome` is set, each call completes synchronously with it;
/// otherwise the completion stays pending until the test completes the oldest call.
private final class FakeScreensaverStarter: ScreensaverStarting {
    var outcome: ScreensaverOutcome?
    private(set) var calls = 0
    private var pending: [(ScreensaverOutcome) -> Void] = []

    func startNow(completion: @escaping (ScreensaverOutcome) -> Void) {
        calls += 1
        if let outcome = outcome {
            completion(outcome)
        } else {
            pending.append(completion)
        }
    }

    /// Completes the oldest pending call with the given outcome.
    func completeOldest(with outcome: ScreensaverOutcome) {
        guard !pending.isEmpty else { return }
        let completion = pending.removeFirst()
        completion(outcome)
    }
}

/// Stands in for the main run loop timer of ScreensaverBackstop: the test fires the tick by hand and records starts and stops.
private final class FakeBackstopTimer {
    private(set) var starts = 0
    private(set) var stops = 0
    private(set) var running = false
    private var tick: (() -> Void)?

    /// The scheduler seam: records the start and returns a cancel closure that records the stop.
    func schedule(_ interval: TimeInterval, _ tick: @escaping () -> Void) -> () -> Void {
        starts += 1
        running = true
        self.tick = tick
        return { [weak self] in
            guard let self, self.running else { return }
            self.stops += 1
            self.running = false
            self.tick = nil
        }
    }

    /// Runs one tick, as the run loop would once per interval while the timer runs.
    func fire() {
        tick?()
    }
}

/// Answers the backstop probe from a fixed sequence; once the sequence runs out it answers nil.
private final class FakeSaverProbe {
    private var answers: [Bool?]
    private(set) var reads = 0

    init(_ answers: [Bool?]) {
        self.answers = answers
    }

    func read() -> Bool? {
        reads += 1
        guard !answers.isEmpty else { return nil }
        return answers.removeFirst()
    }
}

/// Counts how many times the fake lock symbol ran. A @convention(c) function cannot capture
/// context, so the counter lives at file scope.
private var lockSymbolRuns = 0

private let recordLockSymbolRun: @convention(c) () -> Void = { lockSymbolRuns += 1 }

private func makeCoordinator(_ locker: SessionLocking, _ recorder: CoordinatorRecorder,
                             _ starter: ScreensaverStarting = FakeScreensaverStarter()) -> LockCoordinator {
    LockCoordinator(
        locker: locker,
        starter: starter,
        saverActive: {},
        submit: { token, ok, error in
            recorder.submissions.append(Submission(token: token, ok: ok, error: error))
        },
        log: { line in recorder.logs.append(line) }
    )
}

@main
private struct SessionLockTests {
    static func main() {
        oneLockPerTokenAndRepeatedObservationDoesNothing()
        requestedFalseDoesNothingAndKeepsTheLastToken()
        newTokenActsAgain()
        outcomesMapToSubmitAndLog()
        sameTokenWhilePendingDoesNotLockAgain()
        missingSymbolCompletesUnavailableWithoutPolling()
        loadedSymbolRunsOnceAndPollingStopsWhenLocked()
        neverConfirmedCompletesNotConfirmed()
        windowEndsOnlyWhenTheInjectedClockAdvances()
        failedOutcomeIsNotRetriedForTheSameToken()
        screensaverActionStartsTheSaverAndNeverLocks()
        runningCallsSaverActiveBeforeSubmit()
        repeatedScreensaverTokenIsIgnored()
        lockAndNilActionStillUseTheLocker()
        screensaverStarterMissingBundleIsUnavailableAndLaunchesNothing()
        screensaverStarterRunningWhenTheQueryTurnsTrue()
        screensaverStarterSignalStartedConfirms()
        screensaverStarterWithoutSignalIsNotConfirmed()
        screensaverStarterLaunchFailureIsUnavailable()
        screensaverStarterCompletesExactlyOnce()
        signalStartedReturnsTrueOnceThenFalse()
        lateSignalAfterTheWindowDoesNotCompleteAgain()
        overlappingStartsCompleteEachAttemptOnce()
        backstopReportsTheEndOnceOnFirstFalse()
        backstopNeverEndsOnNil()
        backstopIsNotRearmedAfterReportingTheEndForTheSameHold()
        backstopRearmsForADifferentToken()
        print("Session lock tests passed")
    }

    // (1) One lock per token; observing the same token again does nothing.
    private static func oneLockPerTokenAndRepeatedObservationDoesNothing() {
        let locker = FakeLocker()
        locker.outcome = .locked
        let recorder = CoordinatorRecorder()
        let coordinator = makeCoordinator(locker, recorder)

        coordinator.observe(requested: true, token: 9)
        pump()
        coordinator.observe(requested: true, token: 9)
        coordinator.observe(requested: true, token: 9)
        pump()

        expect(locker.calls == 1, "the first observation of a token calls the locker exactly once")
        expect(recorder.submissions == [Submission(token: 9, ok: true, error: nil)],
               "the single lock of a token is submitted once as ok")
    }

    // (2) requested == false does nothing, and does not forget the last handled token.
    private static func requestedFalseDoesNothingAndKeepsTheLastToken() {
        let locker = FakeLocker()
        locker.outcome = .locked
        let recorder = CoordinatorRecorder()
        let coordinator = makeCoordinator(locker, recorder)

        coordinator.observe(requested: false, token: 7)
        coordinator.observe(requested: false, token: nil)
        pump()
        expect(locker.calls == 0 && recorder.submissions.isEmpty && recorder.logs.isEmpty,
               "requested false neither locks, submits, nor logs")

        coordinator.observe(requested: true, token: 7)
        pump()
        expect(locker.calls == 1, "a token observed after requested false is acted on once")

        coordinator.observe(requested: false, token: nil)
        coordinator.observe(requested: true, token: 7)
        pump()
        expect(locker.calls == 1, "requested false does not forget the last handled token")
    }

    // (3) A new token acts again; a nil token does nothing.
    private static func newTokenActsAgain() {
        let locker = FakeLocker()
        locker.outcome = .locked
        let recorder = CoordinatorRecorder()
        let coordinator = makeCoordinator(locker, recorder)

        coordinator.observe(requested: true, token: 1)
        pump()
        coordinator.observe(requested: true, token: 2)
        pump()
        coordinator.observe(requested: true, token: 5)
        pump()
        expect(locker.calls == 3, "each new token calls the locker again")
        expect(recorder.submissions.map(\.token) == [1, 2, 5], "each new token is submitted in order")

        coordinator.observe(requested: true, token: nil)
        pump()
        expect(locker.calls == 3, "a requested observation without a token does nothing")
    }

    // (4) Outcomes map to submit(ok, error) exactly, and each completion writes one log line
    // that carries no identifiers.
    private static func outcomesMapToSubmitAndLog() {
        let cases: [(LockOutcome, Submission)] = [
            (.locked, Submission(token: 4242, ok: true, error: nil)),
            (.unavailable, Submission(token: 4242, ok: false, error: "unavailable")),
            (.notConfirmed, Submission(token: 4242, ok: false, error: "not_confirmed")),
        ]
        for (outcome, expected) in cases {
            let locker = FakeLocker()
            locker.outcome = outcome
            let recorder = CoordinatorRecorder()
            let coordinator = makeCoordinator(locker, recorder)

            coordinator.observe(requested: true, token: 4242)
            pump()

            expect(recorder.submissions == [expected], "\(outcome) is submitted as \(expected)")
            expect(recorder.logs.count == 1 && !recorder.logs[0].isEmpty
                   && !recorder.logs[0].contains("4242"),
                   "\(outcome) writes one short log line without the token")
        }
    }

    // (5) While the first lock is pending, the same token does not call the locker again.
    private static func sameTokenWhilePendingDoesNotLockAgain() {
        let locker = FakeLocker()
        let recorder = CoordinatorRecorder()
        let coordinator = makeCoordinator(locker, recorder)

        coordinator.observe(requested: true, token: 3)
        coordinator.observe(requested: true, token: 3)
        coordinator.observe(requested: true, token: 3)
        pump()
        expect(locker.calls == 1, "the same token does not call the locker while the first call is pending")
        expect(recorder.submissions.isEmpty, "nothing is submitted before the pending lock completes")

        locker.completeOldest(with: .locked)
        pump()
        expect(recorder.submissions == [Submission(token: 3, ok: true, error: nil)],
               "the pending lock is submitted once it completes")

        coordinator.observe(requested: true, token: 3)
        pump()
        expect(locker.calls == 1, "the same token does not lock again after the pending lock completed")
    }

    // (6) SessionLocker without a loadable symbol completes unavailable and never polls.
    private static func missingSymbolCompletesUnavailableWithoutPolling() {
        var polls = 0
        var outcomes: [LockOutcome] = []
        let locker = SessionLocker(
            loadSymbol: { nil },
            isLocked: {
                polls += 1
                return true
            }
        )

        locker.lockNow { outcomes.append($0) }
        waitUntil(timeout: 1) { !outcomes.isEmpty }
        pump()

        expect(outcomes == [.unavailable], "a missing lock symbol completes unavailable")
        expect(polls == 0, "a missing lock symbol never polls the lock state")
    }

    // (7) A loaded symbol runs exactly once, and polling stops at the first confirmed lock.
    private static func loadedSymbolRunsOnceAndPollingStopsWhenLocked() {
        var polls = 0
        var outcomes: [LockOutcome] = []
        let runsBefore = lockSymbolRuns
        let locker = SessionLocker(
            loadSymbol: { recordLockSymbolRun },
            isLocked: {
                polls += 1
                if polls <= 2 {
                    return nil
                }
                return true
            }
        )

        locker.lockNow { outcomes.append($0) }
        waitUntil(timeout: 3) { !outcomes.isEmpty }
        pump()

        expect(outcomes == [.locked], "a confirmed lock completes locked")
        expect(lockSymbolRuns - runsBefore == 1, "the loaded lock symbol runs exactly once")
        expect(polls == 3, "polling continues through unknown answers and stops at the first lock")
    }

    // (8) A session that never reports locked completes notConfirmed once the injected monotonic clock
    // passes confirmWithin. The clock advances 0.1 s per read, so the poll count is exact and no real time is needed.
    private static func neverConfirmedCompletesNotConfirmed() {
        var polls = 0
        var outcomes: [LockOutcome] = []
        var clock: TimeInterval = 1000
        let locker = SessionLocker(
            loadSymbol: { recordLockSymbolRun },
            isLocked: {
                polls += 1
                return false
            },
            confirmWithin: 0.3,
            pollInterval: 0.001,
            now: {
                defer { clock += 0.1 }
                return clock
            }
        )

        locker.lockNow { outcomes.append($0) }
        waitUntil(timeout: 3) { !outcomes.isEmpty }
        pump(0.05)

        expect(outcomes == [.notConfirmed], "a lock that never confirms completes notConfirmed")
        expect(polls == 3, "the window ends exactly when the injected clock passes confirmWithin")
    }

    // (9) The window follows only the injected monotonic clock: while it stands still the lock keeps polling
    // however much real time passes, and it ends as soon as the clock moves past the window.
    private static func windowEndsOnlyWhenTheInjectedClockAdvances() {
        var polls = 0
        var outcomes: [LockOutcome] = []
        var clock: TimeInterval = 50
        let locker = SessionLocker(
            loadSymbol: { recordLockSymbolRun },
            isLocked: {
                polls += 1
                return false
            },
            confirmWithin: 3,
            pollInterval: 0.001,
            now: { clock }
        )

        locker.lockNow { outcomes.append($0) }
        pump(0.1)
        expect(outcomes.isEmpty && polls > 5, "a stopped clock keeps the confirmation window open")

        clock += 2.9
        pump(0.05)
        expect(outcomes.isEmpty, "the window stays open just before confirmWithin")

        clock += 0.1
        waitUntil(timeout: 3) { !outcomes.isEmpty }
        pump(0.05)
        expect(outcomes == [.notConfirmed], "the window ends once the clock reaches confirmWithin")
    }

    // (10) A failed outcome is not retried for the same token; only a new token locks again.
    private static func failedOutcomeIsNotRetriedForTheSameToken() {
        let locker = FakeLocker()
        locker.outcome = .notConfirmed
        let recorder = CoordinatorRecorder()
        let coordinator = makeCoordinator(locker, recorder)

        coordinator.observe(requested: true, token: 6)
        pump()
        coordinator.observe(requested: true, token: 6)
        coordinator.observe(requested: true, token: 6)
        pump()

        expect(locker.calls == 1, "a failed lock is not retried for the same token")
        expect(recorder.submissions == [Submission(token: 6, ok: false, error: "not_confirmed")],
               "the failure of a token is submitted once")

        coordinator.observe(requested: true, token: 7)
        pump()
        expect(locker.calls == 2, "a new token locks again after a failure")
    }

    // (11) The screensaver action starts the OS screensaver and never calls the locker. Each outcome maps to
    // submit(ok, error) and writes exactly one log line that carries no token.
    private static func screensaverActionStartsTheSaverAndNeverLocks() {
        let cases: [(ScreensaverOutcome, Submission, String)] = [
            (.running, Submission(token: 4343, ok: true, error: nil), "screensaver confirmed"),
            (.unavailable, Submission(token: 4343, ok: false, error: "unavailable"), "screensaver failed: unavailable"),
            (.notConfirmed, Submission(token: 4343, ok: false, error: "not_confirmed"), "screensaver failed: not confirmed"),
        ]
        for (outcome, expected, line) in cases {
            let locker = FakeLocker()
            locker.outcome = .locked
            let starter = FakeScreensaverStarter()
            starter.outcome = outcome
            let recorder = CoordinatorRecorder()
            let coordinator = makeCoordinator(locker, recorder, starter)

            coordinator.observe(requested: true, token: 4343, action: "screensaver")
            pump()

            expect(starter.calls == 1 && locker.calls == 0, "\(outcome) starts the screensaver and never locks")
            expect(recorder.submissions == [expected], "\(outcome) is submitted as \(expected)")
            expect(recorder.logs == [line], "\(outcome) writes exactly one log line without the token")
        }
    }

    // (12) A confirmed screensaver records saverActive before the ok submission.
    private static func runningCallsSaverActiveBeforeSubmit() {
        let starter = FakeScreensaverStarter()
        starter.outcome = .running
        var order: [String] = []
        let coordinator = LockCoordinator(
            locker: FakeLocker(),
            starter: starter,
            saverActive: { order.append("saverActive") },
            submit: { token, ok, _ in order.append("submit \(token) \(ok)") },
            log: { _ in }
        )

        coordinator.observe(requested: true, token: 77, action: "screensaver")
        pump()

        expect(order == ["saverActive", "submit 77 true"],
               "a confirmed screensaver records saverActive before the ok submission")
    }

    // (13) A repeated screensaver token does not start the screensaver again.
    private static func repeatedScreensaverTokenIsIgnored() {
        let starter = FakeScreensaverStarter()
        starter.outcome = .running
        let recorder = CoordinatorRecorder()
        let coordinator = makeCoordinator(FakeLocker(), recorder, starter)

        coordinator.observe(requested: true, token: 12, action: "screensaver")
        coordinator.observe(requested: true, token: 12, action: "screensaver")
        pump()

        expect(starter.calls == 1, "the same screensaver token starts the screensaver once")
        expect(recorder.submissions == [Submission(token: 12, ok: true, error: nil)],
               "the same screensaver token is submitted once")
    }

    // (14) The action "lock" and a nil action keep using the locker and never the starter.
    private static func lockAndNilActionStillUseTheLocker() {
        let locker = FakeLocker()
        locker.outcome = .locked
        let starter = FakeScreensaverStarter()
        starter.outcome = .running
        let recorder = CoordinatorRecorder()
        let coordinator = makeCoordinator(locker, recorder, starter)

        coordinator.observe(requested: true, token: 30, action: "lock")
        coordinator.observe(requested: true, token: 31)
        pump()

        expect(locker.calls == 2 && starter.calls == 0, "lock and nil actions call the locker and never the starter")
        expect(recorder.submissions == [Submission(token: 30, ok: true, error: nil),
                                        Submission(token: 31, ok: true, error: nil)],
               "lock and nil actions are submitted as before")
    }

    // (15) A missing engine bundle completes unavailable on a later main turn and launches nothing.
    private static func screensaverStarterMissingBundleIsUnavailableAndLaunchesNothing() {
        var launches = 0
        var outcomes: [ScreensaverOutcome] = []
        let starter = ScreensaverStarter(
            bundleExists: { _ in false },
            launch: { _, _ in launches += 1 },
            isRunning: { nil },
            confirmWithin: 0.3,
            pollInterval: 0.001,
            now: { 0 }
        )

        starter.startNow { outcomes.append($0) }
        expect(outcomes.isEmpty, "a missing bundle does not complete inside startNow")
        waitUntil(timeout: 1) { !outcomes.isEmpty }
        pump(0.05)

        expect(outcomes == [.unavailable], "a missing bundle completes unavailable")
        expect(launches == 0, "a missing bundle launches nothing")
    }

    // (16) The start counts as running once the running query turns true; polling continues through false answers.
    private static func screensaverStarterRunningWhenTheQueryTurnsTrue() {
        var queries = 0
        var outcomes: [ScreensaverOutcome] = []
        let starter = ScreensaverStarter(
            bundleExists: { _ in true },
            launch: { _, launched in launched(true) },
            isRunning: {
                queries += 1
                if queries < 3 { return false }
                return true
            },
            confirmWithin: 3,
            pollInterval: 0.001,
            now: { 0 }
        )

        starter.startNow { outcomes.append($0) }
        waitUntil(timeout: 3) { !outcomes.isEmpty }
        pump(0.05)

        expect(outcomes == [.running], "a true running query completes running")
        expect(queries == 3, "polling continues through false answers and stops at the first true")
    }

    // (17) The didstart signal confirms a pending start at once. A signal with nothing pending returns false and is not
    // kept for a later start, so the start below still needs its own confirmation.
    private static func screensaverStarterSignalStartedConfirms() {
        var outcomes: [ScreensaverOutcome] = []
        let starter = ScreensaverStarter(
            bundleExists: { _ in true },
            launch: { _, launched in launched(true) },
            isRunning: { false },
            confirmWithin: 3,
            pollInterval: 0.001,
            now: { 0 }
        )

        expect(!starter.signalStarted(), "a signal with nothing pending returns false")
        starter.startNow { outcomes.append($0) }
        pump(0.05)
        expect(outcomes.isEmpty, "a signal sent before the start does not confirm the later start")

        starter.signalStarted()
        waitUntil(timeout: 1) { !outcomes.isEmpty }
        pump(0.05)
        expect(outcomes == [.running], "the didstart signal confirms a pending start")
    }

    // (18) Without a signal or a true query inside the 3 s window, the start is not confirmed.
    private static func screensaverStarterWithoutSignalIsNotConfirmed() {
        var clock: TimeInterval = 100
        var outcomes: [ScreensaverOutcome] = []
        let starter = ScreensaverStarter(
            bundleExists: { _ in true },
            launch: { _, launched in launched(true) },
            isRunning: { false },
            confirmWithin: 3,
            pollInterval: 0.001,
            now: { clock }
        )

        starter.startNow { outcomes.append($0) }
        pump(0.1)
        expect(outcomes.isEmpty, "the window stays open while the clock has not moved")

        clock += 2
        pump(0.05)
        expect(outcomes.isEmpty, "the window stays open just before confirmWithin")

        clock += 1
        waitUntil(timeout: 3) { !outcomes.isEmpty }
        pump(0.05)
        expect(outcomes == [.notConfirmed], "the window ends once the clock reaches confirmWithin")
    }

    // (19) A launch that reports failure before any confirmation completes unavailable.
    private static func screensaverStarterLaunchFailureIsUnavailable() {
        var outcomes: [ScreensaverOutcome] = []
        let starter = ScreensaverStarter(
            bundleExists: { _ in true },
            launch: { _, launched in launched(false) },
            isRunning: { false },
            confirmWithin: 3,
            pollInterval: 0.001,
            now: { 0 }
        )

        starter.startNow { outcomes.append($0) }
        waitUntil(timeout: 1) { !outcomes.isEmpty }
        pump(0.05)

        expect(outcomes == [.unavailable], "a failed launch completes unavailable")
    }

    // (20) The first outcome wins: a didstart signal, a late launch failure and the window end report once.
    private static func screensaverStarterCompletesExactlyOnce() {
        var clock: TimeInterval = 10
        var outcomes: [ScreensaverOutcome] = []
        var reportLaunch: ((Bool) -> Void)?
        let starter = ScreensaverStarter(
            bundleExists: { _ in true },
            launch: { _, launched in reportLaunch = launched },
            isRunning: { false },
            confirmWithin: 0.3,
            pollInterval: 0.001,
            now: { clock }
        )

        starter.startNow { outcomes.append($0) }
        starter.signalStarted()
        reportLaunch?(false)
        clock += 1
        pump(0.2)

        expect(outcomes == [.running], "the completion runs exactly once, with the first outcome")
    }

    // (21) The first signal completes a pending start and returns true; a second signal finds nothing unfinished and returns false.
    private static func signalStartedReturnsTrueOnceThenFalse() {
        var outcomes: [ScreensaverOutcome] = []
        let starter = ScreensaverStarter(
            bundleExists: { _ in true },
            launch: { _, launched in launched(true) },
            isRunning: { false },
            confirmWithin: 3,
            pollInterval: 0.001,
            now: { 0 }
        )

        starter.startNow { outcomes.append($0) }
        expect(starter.signalStarted(), "a signal that completes a pending start returns true")
        expect(!starter.signalStarted(), "a second signal finds nothing unfinished and returns false")
        pump(0.05)
        expect(outcomes == [.running], "the pending start completes once, as running")
    }

    // (22) The window ends first; a signal that arrives later does not complete the attempt again.
    private static func lateSignalAfterTheWindowDoesNotCompleteAgain() {
        var clock: TimeInterval = 40
        var outcomes: [ScreensaverOutcome] = []
        let starter = ScreensaverStarter(
            bundleExists: { _ in true },
            launch: { _, launched in launched(true) },
            isRunning: { false },
            confirmWithin: 0.3,
            pollInterval: 0.001,
            now: { clock }
        )

        starter.startNow { outcomes.append($0) }
        clock += 1
        waitUntil(timeout: 1) { !outcomes.isEmpty }
        pump(0.05)
        expect(outcomes == [.notConfirmed], "the window ends without a confirmation")

        expect(!starter.signalStarted(), "a signal after the window finds no unfinished attempt")
        pump(0.05)
        expect(outcomes == [.notConfirmed], "the late signal does not complete the attempt again")
    }

    // (23) Two starts in flight each complete exactly once: the signal confirms the latest one, the running query the earlier one.
    private static func overlappingStartsCompleteEachAttemptOnce() {
        var running = false
        var first: [ScreensaverOutcome] = []
        var second: [ScreensaverOutcome] = []
        let starter = ScreensaverStarter(
            bundleExists: { _ in true },
            launch: { _, launched in launched(true) },
            isRunning: { running },
            confirmWithin: 3,
            pollInterval: 0.001,
            now: { 0 }
        )

        starter.startNow { first.append($0) }
        starter.startNow { second.append($0) }
        expect(starter.signalStarted(), "the signal completes the latest pending start")
        expect(second == [.running], "the latest start completes running from the signal")

        running = true
        pump(0.05)
        expect(first == [.running], "the earlier overlapping start completes once, from the running query")

        expect(!starter.signalStarted(), "no unfinished start is left for a later signal")
        pump(0.05)
        expect(first == [.running] && second == [.running], "each start completes exactly once")
    }

    // (24) The first false answer after a nil and a true reports the end once and stops the poll.
    private static func backstopReportsTheEndOnceOnFirstFalse() {
        let probe = FakeSaverProbe([nil, true, false, false])
        let timer = FakeBackstopTimer()
        var reports = 0
        let backstop = ScreensaverBackstop(probe: { probe.read() }, report: { reports += 1 }, schedule: timer.schedule)

        backstop.update(lockedByScreensaver: true, token: 5)
        expect(timer.running && timer.starts == 1, "a held screensaver starts the poll once")
        timer.fire()
        timer.fire()
        expect(reports == 0 && timer.running, "nil and true answers do not end the screensaver")
        timer.fire()
        expect(reports == 1, "the first false answer reports the end")
        expect(!timer.running && timer.stops == 1, "the poll stops once the end is reported")
        timer.fire()
        expect(reports == 1 && probe.reads == 3, "a stopped poll never asks again, so the second false is not reported")
    }

    // (25) A probe that never answers false never ends the screensaver, however long the poll runs.
    private static func backstopNeverEndsOnNil() {
        let probe = FakeSaverProbe([])
        let timer = FakeBackstopTimer()
        var reports = 0
        let backstop = ScreensaverBackstop(probe: { probe.read() }, report: { reports += 1 }, schedule: timer.schedule)

        backstop.update(lockedByScreensaver: true, token: 6)
        for _ in 0..<5 {
            timer.fire()
        }
        expect(reports == 0 && timer.running && probe.reads == 5, "nil answers never count as ended and keep the poll running")
        backstop.stop()
        expect(!timer.running, "stop ends the poll")
    }

    // (26) After the end is reported for a hold, repeated snapshots of the same hold do not start the poll again.
    private static func backstopIsNotRearmedAfterReportingTheEndForTheSameHold() {
        let probe = FakeSaverProbe([false, false])
        let timer = FakeBackstopTimer()
        var reports = 0
        let backstop = ScreensaverBackstop(probe: { probe.read() }, report: { reports += 1 }, schedule: timer.schedule)

        backstop.update(lockedByScreensaver: true, token: 9)
        timer.fire()
        expect(reports == 1 && !timer.running, "the end of the hold is reported once and the poll stops")
        backstop.update(lockedByScreensaver: true, token: 9)
        backstop.update(lockedByScreensaver: true, token: 9)
        expect(timer.starts == 1 && !timer.running, "snapshots that still show the same hold do not re-arm the poll")
        timer.fire()
        expect(reports == 1 && probe.reads == 1, "no poll runs for the same hold after its end was reported")
    }

    // (27) A hold with a different token arms the poll again, and its own end is reported.
    private static func backstopRearmsForADifferentToken() {
        let probe = FakeSaverProbe([false, false])
        let timer = FakeBackstopTimer()
        var reports = 0
        let backstop = ScreensaverBackstop(probe: { probe.read() }, report: { reports += 1 }, schedule: timer.schedule)

        backstop.update(lockedByScreensaver: true, token: 9)
        timer.fire()
        backstop.update(lockedByScreensaver: true, token: 10)
        expect(timer.starts == 2 && timer.running, "a different token arms the poll again")
        timer.fire()
        expect(reports == 2, "the end of the new hold is reported too")
    }
}
