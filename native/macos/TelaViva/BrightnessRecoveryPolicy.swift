import Foundation

/// Bounded retry schedule for a monitor whose initial brightness read failed.
struct BrightnessRecoveryPolicy {
    static let delays: [TimeInterval] = [2, 5, 10, 30, 60]
    private(set) var attempt = 0

    /// Delay before the next attempt, or nil when the budget is spent.
    mutating func nextDelay() -> TimeInterval? {
        guard attempt < Self.delays.count else { return nil }
        defer { attempt += 1 }
        return Self.delays[attempt]
    }

    mutating func reset() { attempt = 0 }
}
