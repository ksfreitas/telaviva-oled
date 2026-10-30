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
        expect(policy.attempt == 1, "one call after reset consumes one attempt")
    }

    private static func exhaustedPolicyStaysExhausted() {
        var policy = BrightnessRecoveryPolicy()
        for _ in BrightnessRecoveryPolicy.delays { _ = policy.nextDelay() }
        for _ in 0..<3 {
            expect(policy.nextDelay() == nil, "exhausted policy keeps returning nil")
        }
        expect(policy.attempt == BrightnessRecoveryPolicy.delays.count,
               "attempt does not grow beyond the schedule")
    }
}
