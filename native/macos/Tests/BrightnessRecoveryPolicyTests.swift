import Foundation

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else { fatalError("BrightnessRecoveryPolicyTests: \(message)") }
}

@main
private struct BrightnessRecoveryPolicyTests {
    static func main() {
        delaysFollowTheSchedule()
        resetRestoresTheBudget()
        exhaustedPolicyStaysExhausted()
        planSchedulesOneTimerAtATime()
        planWalksTheWholeSchedule()
        budgetResetDoesNotWaitForAPendingTimer()
        gaveUpIsReportedOncePerBudget()
        nothingIncompleteResetsTheBudget()
        print("Brightness recovery policy tests passed")
    }

    private static func delaysFollowTheSchedule() {
        var policy = BrightnessRecoveryPolicy()
        expect(policy.nextDelay() == 2, "first retry waits 2 seconds")
        expect(policy.nextDelay() == 5, "second retry waits 5 seconds")
        expect(policy.nextDelay() == 10, "third retry waits 10 seconds")
        expect(policy.nextDelay() == 30, "fourth retry waits 30 seconds")
        expect(policy.nextDelay() == 60, "fifth retry waits 60 seconds")
        expect(policy.nextDelay() == nil, "budget ends after the fifth retry")
    }

    private static func resetRestoresTheBudget() {
        var policy = BrightnessRecoveryPolicy()
        for _ in BrightnessRecoveryPolicy.delays { _ = policy.nextDelay() }
        policy.reset()
        expect(policy.nextDelay() == 2, "reset restores the first delay")
        expect(policy.nextDelay() == 5, "the next call after reset follows the schedule again")
    }

    private static func exhaustedPolicyStaysExhausted() {
        var policy = BrightnessRecoveryPolicy()
        for _ in BrightnessRecoveryPolicy.delays { _ = policy.nextDelay() }
        for _ in 0..<3 {
            expect(policy.nextDelay() == nil, "exhausted policy keeps returning nil")
        }
        policy.reset()
        expect(policy.nextDelay() == 2, "reset after exhaustion restores the first delay")
    }

    private static func planSchedulesOneTimerAtATime() {
        var policy = BrightnessRecoveryPolicy()
        expect(policy.plan(hasIncomplete: true) == .schedule(delay: 2, attempt: 1), "first plan schedules the first retry")
        expect(policy.plan(hasIncomplete: true) == .unchanged, "a pending timer blocks a second one")
        expect(policy.plan(hasIncomplete: true) == .unchanged, "still blocked while pending")
        policy.timerFired()
        expect(policy.plan(hasIncomplete: true) == .schedule(delay: 5, attempt: 2), "after the timer fired the next retry is scheduled")
    }

    private static func planWalksTheWholeSchedule() {
        var policy = BrightnessRecoveryPolicy()
        for (index, delay) in BrightnessRecoveryPolicy.delays.enumerated() {
            expect(policy.plan(hasIncomplete: true) == .schedule(delay: delay, attempt: index + 1),
                   "retry \(index + 1) waits \(delay) seconds")
            policy.timerFired()
        }
        expect(policy.plan(hasIncomplete: true) == .gaveUp, "the pass after the last retry gives up")
    }

    private static func budgetResetDoesNotWaitForAPendingTimer() {
        var policy = BrightnessRecoveryPolicy()
        _ = policy.plan(hasIncomplete: true)
        expect(policy.plan(hasIncomplete: true) == .unchanged, "the first timer is pending")
        policy.reset()
        expect(policy.plan(hasIncomplete: true) == .schedule(delay: 2, attempt: 1),
               "after a reset the next pass schedules at once with the full budget")
    }

    private static func gaveUpIsReportedOncePerBudget() {
        var policy = BrightnessRecoveryPolicy()
        for _ in BrightnessRecoveryPolicy.delays {
            _ = policy.plan(hasIncomplete: true)
            policy.timerFired()
        }
        expect(policy.plan(hasIncomplete: true) == .gaveUp, "first exhausted pass reports giving up")
        for _ in 0..<3 {
            expect(policy.plan(hasIncomplete: true) == .unchanged, "later exhausted passes stay silent")
        }
        policy.reset()
        for _ in BrightnessRecoveryPolicy.delays {
            _ = policy.plan(hasIncomplete: true)
            policy.timerFired()
        }
        expect(policy.plan(hasIncomplete: true) == .gaveUp, "a new budget can report giving up again")
    }

    private static func nothingIncompleteResetsTheBudget() {
        var policy = BrightnessRecoveryPolicy()
        for _ in BrightnessRecoveryPolicy.delays {
            _ = policy.plan(hasIncomplete: true)
            policy.timerFired()
        }
        expect(policy.plan(hasIncomplete: true) == .gaveUp, "budget is spent")
        expect(policy.plan(hasIncomplete: false) == .idle, "nothing incomplete is idle")
        expect(policy.plan(hasIncomplete: true) == .schedule(delay: 2, attempt: 1), "the budget is full again")
        expect(policy.plan(hasIncomplete: false) == .idle, "idle while a timer is pending asks for it to be cancelled")
        expect(policy.plan(hasIncomplete: true) == .schedule(delay: 2, attempt: 1),
               "the cancelled timer no longer blocks a new one")
    }
}
