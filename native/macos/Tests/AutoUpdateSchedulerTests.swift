import Foundation

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else {
        FileHandle.standardError.write(Data("AutoUpdateSchedulerTests: \(message)\n".utf8))
        exit(1)
    }
}

private let hour: TimeInterval = 3600
private let testStart = Date(timeIntervalSince1970: 1_800_000_000)

/// A UserDefaults suite of its own, so the tests never touch the app's preferences.
/// The caller removes it with removePersistentDomain(forName:).
private func makeSuite() -> (defaults: UserDefaults, name: String) {
    let name = UUID().uuidString
    guard let defaults = UserDefaults(suiteName: name) else {
        expect(false, "a UserDefaults suite can be opened")
        exit(1)
    }
    return (defaults, name)
}

/// A clock the test moves by hand.
private final class FakeClock {
    var date: Date

    init(_ date: Date) {
        self.date = date
    }
}

/// Records every timer the scheduler arms. Firing or cancelling a timer retires it, as Foundation would.
private final class FakeTimers {
    struct Armed {
        let delay: TimeInterval
        let action: @MainActor () -> Void
        var isLive = true
    }

    private(set) var armed: [Armed] = []
    private(set) var cancels = 0

    /// The timers that are armed and have neither fired nor been cancelled.
    var live: [Armed] {
        armed.filter { $0.isLive }
    }

    func schedule(_ delay: TimeInterval, _ action: @escaping @MainActor () -> Void) -> AutoUpdateScheduler.Cancel {
        let index = armed.count
        armed.append(Armed(delay: delay, action: action))
        return { self.cancel(index) }
    }

    /// Runs the action of the timer at `index`, as if Foundation had fired it. It also runs a cancelled
    /// timer's action, which is how a late fire is tested.
    @MainActor
    func fire(_ index: Int) {
        armed[index].isLive = false
        let action = armed[index].action
        action()
    }

    private func cancel(_ index: Int) {
        cancels += 1
        armed[index].isLive = false
    }
}

/// Counts the checks the scheduler runs.
private final class FakeCheck {
    private(set) var calls = 0

    func run() {
        calls += 1
    }
}

private struct SchedulerHarness {
    let scheduler: AutoUpdateScheduler
    let preferences: InMemoryUpdatePreferences
    let clock: FakeClock
    let timers: FakeTimers
    let check: FakeCheck
}

@main
@MainActor
private struct AutoUpdateSchedulerTests {
    static func main() async {
        registeredDefaultIsOn()
        storedFalseWins()
        storedDateRoundTrips()
        settingLastAttemptToNilClearsIt()
        isDueIsFalseWhenOffEvenWhenLongOverdue()
        isDueIsTrueWithoutAnAttempt()
        isDueIsFalseJustBeforeSixHours()
        isDueIsTrueAtExactlySixHours()
        isDueIsTrueWhenTheClockMovedBack()
        delayIsZeroWithoutAnAttempt()
        delayIsZeroWhenOverdue()
        delayIsTheRemainingTime()
        delayIsNeverAboveTheIntervalWhenTheClockMovedBack()
        delayIsNeverNegative()
        startWithDuePreferenceArmsNoDelay()
        startWithRecentAttemptArmsTheRemainingDelay()
        disabledAtStartArmsNothing()
        firingStoresTheAttemptBeforeTheCheckAndRunsItOnce()
        startTwiceLeavesOneLiveTimer()
        turningTheSwitchOffCancelsAndALateFireDoesNothing()
        turningTheSwitchOnArmsAgain()
        settingTheSameValueDoesNotRearm()
        notDueFireDoesNotCheckAndRearmsForTheRemainder()
        timerFiredAtTheArmedDueTimeRunsTheCheck()
        timerFiredWithTheClockBehindTheAttemptRunsTheCheck()
        restartDoesNotRepeatTheRequest()
        foundationScheduleCancelStopsTheTimer()
        foundationScheduleFiresOnTheMainRunLoop()
        print("Auto update scheduler tests passed")
    }

    // MARK: - UserDefaults store

    private static func registeredDefaultIsOn() {
        let (defaults, name) = makeSuite()
        let preferences = UserDefaultsUpdatePreferences(defaults: defaults)
        expect(preferences.isEnabled, "an unset switch reads as on")
        expect(defaults.bool(forKey: "autoUpdateCheck"), "the registered default for autoUpdateCheck is true")
        expect(preferences.lastAttempt == nil, "no attempt is stored at first")
        defaults.removePersistentDomain(forName: name)
    }

    private static func storedFalseWins() {
        let (defaults, name) = makeSuite()
        let preferences = UserDefaultsUpdatePreferences(defaults: defaults)
        preferences.isEnabled = false
        expect(!preferences.isEnabled, "a stored false wins over the registered true")
        expect(!UserDefaultsUpdatePreferences(defaults: defaults).isEnabled,
               "a stored false survives reopening the preferences")
        defaults.removePersistentDomain(forName: name)
    }

    private static func storedDateRoundTrips() {
        let (defaults, name) = makeSuite()
        let attempt = testStart.addingTimeInterval(-hour)
        let preferences = UserDefaultsUpdatePreferences(defaults: defaults)
        preferences.lastAttempt = attempt
        expect(preferences.lastAttempt == attempt, "a stored attempt time reads back unchanged")
        expect(UserDefaultsUpdatePreferences(defaults: defaults).lastAttempt == attempt,
               "the attempt time survives reopening the preferences")
        defaults.removePersistentDomain(forName: name)
    }

    private static func settingLastAttemptToNilClearsIt() {
        let (defaults, name) = makeSuite()
        let preferences = UserDefaultsUpdatePreferences(defaults: defaults)
        preferences.lastAttempt = testStart
        preferences.lastAttempt = nil
        expect(preferences.lastAttempt == nil, "setting the attempt to nil reads back as nil")
        expect(defaults.object(forKey: "lastUpdateAttempt") == nil,
               "setting the attempt to nil removes the stored key")
        defaults.removePersistentDomain(forName: name)
    }

    // MARK: - Policy: isDue

    private static func isDueIsFalseWhenOffEvenWhenLongOverdue() {
        let tenDaysAgo = testStart.addingTimeInterval(-10 * 24 * hour)
        expect(!AutoUpdatePolicy.isDue(enabled: false, lastAttempt: tenDaysAgo, now: testStart),
               "a switched-off check is not due, even ten days overdue")
    }

    private static func isDueIsTrueWithoutAnAttempt() {
        expect(AutoUpdatePolicy.isDue(enabled: true, lastAttempt: nil, now: testStart),
               "an enabled check with no attempt is due")
    }

    private static func isDueIsFalseJustBeforeSixHours() {
        let attempt = testStart.addingTimeInterval(-(6 * hour - 1))
        expect(!AutoUpdatePolicy.isDue(enabled: true, lastAttempt: attempt, now: testStart),
               "5 h 59 min 59 s after the attempt is not due")
    }

    private static func isDueIsTrueAtExactlySixHours() {
        let attempt = testStart.addingTimeInterval(-6 * hour)
        expect(AutoUpdatePolicy.isDue(enabled: true, lastAttempt: attempt, now: testStart),
               "exactly six hours after the attempt is due")
    }

    private static func isDueIsTrueWhenTheClockMovedBack() {
        let attemptInTheFuture = testStart.addingTimeInterval(hour)
        expect(AutoUpdatePolicy.isDue(enabled: true, lastAttempt: attemptInTheFuture, now: testStart),
               "an attempt later than now, because the clock moved back, is due")
    }

    // MARK: - Policy: delay

    private static func delayIsZeroWithoutAnAttempt() {
        expect(AutoUpdatePolicy.delay(lastAttempt: nil, now: testStart) == 0,
               "the delay is 0 when there is no attempt")
    }

    private static func delayIsZeroWhenOverdue() {
        expect(AutoUpdatePolicy.delay(lastAttempt: testStart.addingTimeInterval(-7 * hour), now: testStart) == 0,
               "the delay is 0 when the attempt is more than six hours old")
        expect(AutoUpdatePolicy.delay(lastAttempt: testStart.addingTimeInterval(-6 * hour), now: testStart) == 0,
               "the delay is 0 at exactly six hours")
    }

    private static func delayIsTheRemainingTime() {
        let attempt = testStart.addingTimeInterval(-4 * hour)
        expect(AutoUpdatePolicy.delay(lastAttempt: attempt, now: testStart) == 2 * hour,
               "four hours after the attempt, two hours remain")
    }

    private static func delayIsNeverAboveTheIntervalWhenTheClockMovedBack() {
        let attemptInTheFuture = testStart.addingTimeInterval(hour)
        expect(AutoUpdatePolicy.delay(lastAttempt: attemptInTheFuture, now: testStart) == 0,
               "a clock moved back by an hour gives a delay of 0")
        expect(AutoUpdatePolicy.delay(lastAttempt: testStart, now: testStart) == AutoUpdatePolicy.interval,
               "a fresh attempt gives the full interval and no more")
    }

    private static func delayIsNeverNegative() {
        let offsets: [TimeInterval] = [-100 * hour, -6 * hour, -1, 0, hour]
        for offset in offsets {
            let remaining = AutoUpdatePolicy.delay(lastAttempt: testStart.addingTimeInterval(offset), now: testStart)
            expect(remaining >= 0 && remaining <= AutoUpdatePolicy.interval,
                   "the delay stays between 0 and the interval for an offset of \(offset) seconds")
        }
    }

    // MARK: - Scheduler

    /// A harness on a fake clock that starts at `testStart`. The check asserts that the attempt is stored first.
    private static func makeHarness(isEnabled: Bool = true, lastAttempt: Date? = nil) -> SchedulerHarness {
        let clock = FakeClock(testStart)
        let preferences = InMemoryUpdatePreferences(isEnabled: isEnabled, lastAttempt: lastAttempt)
        let timers = FakeTimers()
        let check = FakeCheck()
        let scheduler = AutoUpdateScheduler(preferences: preferences, now: { clock.date },
                                            schedule: timers.schedule) {
            expect(preferences.lastAttempt == clock.date, "the attempt is stored before the check runs")
            check.run()
        }
        return SchedulerHarness(scheduler: scheduler, preferences: preferences, clock: clock,
                                timers: timers, check: check)
    }

    private static func startWithDuePreferenceArmsNoDelay() {
        let harness = makeHarness(lastAttempt: nil)
        harness.scheduler.start()
        expect(harness.timers.live.count == 1, "start arms exactly one timer")
        expect(harness.timers.live.first?.delay == 0, "a due preference arms a delay of 0")
        expect(harness.check.calls == 0, "start does not run the check itself")
    }

    private static func startWithRecentAttemptArmsTheRemainingDelay() {
        let harness = makeHarness(lastAttempt: testStart.addingTimeInterval(-hour))
        harness.scheduler.start()
        expect(harness.timers.live.count == 1 && harness.timers.live[0].delay == 5 * hour,
               "an attempt one hour ago arms a delay of five hours")
    }

    private static func disabledAtStartArmsNothing() {
        let harness = makeHarness(isEnabled: false, lastAttempt: nil)
        harness.scheduler.start()
        expect(harness.timers.armed.isEmpty, "a switched-off check arms no timer at start")
    }

    private static func firingStoresTheAttemptBeforeTheCheckAndRunsItOnce() {
        let harness = makeHarness(lastAttempt: nil)
        harness.scheduler.start()
        harness.timers.fire(0)
        expect(harness.check.calls == 1, "firing runs the check exactly once")
        expect(harness.preferences.lastAttempt == testStart, "firing stores the attempt time")
        expect(harness.timers.live.count == 1 && harness.timers.live[0].delay == 6 * hour,
               "after the check the next timer is a full six hours away")
    }

    private static func startTwiceLeavesOneLiveTimer() {
        let harness = makeHarness(lastAttempt: nil)
        harness.scheduler.start()
        harness.scheduler.start()
        expect(harness.timers.armed.count == 2, "two starts arm two timers in total")
        expect(harness.timers.cancels == 1, "the second start cancels the first timer")
        expect(harness.timers.live.count == 1, "exactly one timer is live after two starts")
    }

    private static func turningTheSwitchOffCancelsAndALateFireDoesNothing() {
        let harness = makeHarness(lastAttempt: nil)
        harness.scheduler.start()
        harness.scheduler.isEnabled = false
        expect(harness.timers.cancels == 1, "switching off cancels the pending timer")
        expect(harness.timers.live.isEmpty, "no timer is live while the switch is off")
        harness.timers.fire(0)
        expect(harness.check.calls == 0, "a late fire of the old timer does not run the check")
        expect(harness.timers.armed.count == 1, "a late fire arms nothing while the switch is off")
        expect(harness.preferences.lastAttempt == nil, "a late fire stores no attempt")
    }

    private static func turningTheSwitchOnArmsAgain() {
        let harness = makeHarness(isEnabled: false, lastAttempt: nil)
        harness.scheduler.start()
        harness.scheduler.isEnabled = true
        expect(harness.timers.live.count == 1 && harness.timers.live[0].delay == 0,
               "switching on arms the due check at once")
        expect(harness.scheduler.isEnabled, "the switch reads back as on")
    }

    private static func settingTheSameValueDoesNotRearm() {
        let harness = makeHarness(lastAttempt: nil)
        harness.scheduler.start()
        harness.scheduler.isEnabled = true
        expect(harness.timers.armed.count == 1 && harness.timers.cancels == 0,
               "setting the switch to the value it already has does not re-arm")
    }

    private static func notDueFireDoesNotCheckAndRearmsForTheRemainder() {
        let attempt = testStart.addingTimeInterval(-hour)
        let harness = makeHarness(lastAttempt: attempt)
        harness.scheduler.start()
        harness.timers.fire(0)
        expect(harness.check.calls == 0, "a fire while not due does not run the check")
        expect(harness.preferences.lastAttempt == attempt, "a fire while not due leaves the attempt unchanged")
        expect(harness.timers.live.count == 1 && harness.timers.live[0].delay == 5 * hour,
               "a fire while not due re-arms for the remaining five hours")
    }

    // MARK: - Armed timer and the clock

    private static func timerFiredAtTheArmedDueTimeRunsTheCheck() {
        let harness = makeHarness(lastAttempt: testStart.addingTimeInterval(-5 * hour))
        harness.scheduler.start()
        expect(harness.timers.live.count == 1, "start arms exactly one timer")
        let delay = harness.timers.live[0].delay
        expect(delay == hour, "an attempt five hours ago arms the remaining one hour")
        // The clock reaches the armed due time before the timer fires.
        harness.clock.date = testStart.addingTimeInterval(delay)
        harness.timers.fire(0)
        expect(harness.check.calls == 1, "the timer fired at its due time runs the check exactly once")
        expect(harness.preferences.lastAttempt == harness.clock.date,
               "the attempt is stored at the clock time of the fire")
        expect(harness.timers.live.count == 1 && harness.timers.live[0].delay == 6 * hour,
               "after the check the next timer is six hours away")
    }

    private static func timerFiredWithTheClockBehindTheAttemptRunsTheCheck() {
        let harness = makeHarness(lastAttempt: testStart.addingTimeInterval(-hour))
        harness.scheduler.start()
        expect(harness.timers.live.count == 1 && harness.timers.live[0].delay == 5 * hour,
               "an attempt one hour ago arms five hours before the clock moves back")
        // The clock moves back to before the attempt, then the armed timer fires.
        let behind = testStart.addingTimeInterval(-2 * hour)
        harness.clock.date = behind
        harness.timers.fire(0)
        expect(harness.check.calls == 1, "a clock behind the attempt counts as due and runs the check once")
        expect(harness.preferences.lastAttempt == behind,
               "the attempt is stored at the clock time that is behind the old attempt")
    }

    // MARK: - Restart over UserDefaults

    private static func restartDoesNotRepeatTheRequest() {
        let (defaults, name) = makeSuite()
        // The first launch: the check runs once and stores the attempt in the suite.
        let clockA = FakeClock(testStart)
        let timersA = FakeTimers()
        let checkA = FakeCheck()
        let schedulerA = AutoUpdateScheduler(preferences: UserDefaultsUpdatePreferences(defaults: defaults),
                                             now: { clockA.date }, schedule: timersA.schedule) {
            checkA.run()
        }
        schedulerA.start()
        timersA.fire(0)
        expect(checkA.calls == 1, "the first launch runs the check once")

        // A restart one hour later, on a new store over the same suite.
        let clockB = FakeClock(testStart.addingTimeInterval(hour))
        let timersB = FakeTimers()
        let checkB = FakeCheck()
        let schedulerB = AutoUpdateScheduler(preferences: UserDefaultsUpdatePreferences(defaults: defaults),
                                             now: { clockB.date }, schedule: timersB.schedule) {
            checkB.run()
        }
        schedulerB.start()
        expect(checkB.calls == 0, "a restart within six hours does not run the check again")
        expect(timersB.live.count == 1 && timersB.live[0].delay == 5 * hour,
               "a restart one hour later arms the remaining five hours")
        defaults.removePersistentDomain(forName: name)
    }

    // MARK: - Foundation timer on the main run loop

    private static func foundationScheduleCancelStopsTheTimer() {
        let check = FakeCheck()
        // The delay is 0 so the timer would fire during the run loop below if the cancel did nothing.
        // A cancelled timer never fires, so this is not flaky.
        let cancel = AutoUpdateScheduler.foundationSchedule(0) {
            check.run()
        }
        cancel()
        RunLoop.main.run(until: Date().addingTimeInterval(0.3))
        expect(check.calls == 0, "a cancelled Foundation timer does not run its action")
    }

    private static func foundationScheduleFiresOnTheMainRunLoop() {
        let check = FakeCheck()
        var ranOnMainThread: [Bool] = []
        _ = AutoUpdateScheduler.foundationSchedule(0) {
            check.run()
            ranOnMainThread.append(Thread.isMainThread)
        }
        // The timer tolerance is 60 s, so the system may fire it late. It normally fires within a second.
        let deadline = Date().addingTimeInterval(70)
        while check.calls < 1 && Date() < deadline {
            RunLoop.main.run(until: Date().addingTimeInterval(0.2))
        }
        expect(check.calls == 1, "a zero-delay Foundation timer fires once within 70 s")
        expect(ranOnMainThread == [true], "the Foundation timer action runs on the main thread")
        // One-shot: a further run of the loop must not fire it again.
        RunLoop.main.run(until: Date().addingTimeInterval(0.2))
        expect(check.calls == 1, "a Foundation timer is one-shot and does not fire again")
    }
}
