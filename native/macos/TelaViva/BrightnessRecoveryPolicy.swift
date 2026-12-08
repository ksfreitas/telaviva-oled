import Foundation

/// Bounded retry schedule for a monitor whose initial brightness read failed.
///
/// Besides the delay table it owns the scheduling decision (budget reset, "gave up" reported once per
/// budget, a single pending timer) so the hardware-free logic can be unit tested. The caller owns the
/// actual timer and must cancel it whenever `reset()` is called or `plan` returns `.idle`.
struct BrightnessRecoveryPolicy {
    static let delays: [TimeInterval] = [2, 5, 10, 30, 60]
    private(set) var attempt = 0
    private(set) var gaveUp = false
    private(set) var timerPending = false

    /// What the caller should do after a discovery pass.
    enum Decision: Equatable {
        /// Nothing is incomplete (the budget was reset): cancel any queued timer.
        case idle
        /// Keep the current state: a timer is already queued, or the budget is spent and was already reported.
        case unchanged
        /// The budget is spent. Returned once per budget, so the caller logs it once.
        case gaveUp
        /// Queue exactly one timer after `delay`; `attempt` is the 1-based number of this retry.
        case schedule(delay: TimeInterval, attempt: Int)
    }

    /// Delay before the next attempt, or nil when the budget is spent.
    mutating func nextDelay() -> TimeInterval? {
        guard attempt < Self.delays.count else { return nil }
        defer { attempt += 1 }
        return Self.delays[attempt]
    }

    /// Restores the full budget. Any queued timer no longer counts as pending, so the caller must cancel it
    /// and a fresh one can be scheduled right away instead of waiting for the old one.
    mutating func reset() {
        attempt = 0
        gaveUp = false
        timerPending = false
    }

    /// Decides the next step once discovery has finished; `hasIncomplete` tells whether any monitor still
    /// lacks its initial brightness read.
    mutating func plan(hasIncomplete: Bool) -> Decision {
        guard hasIncomplete else {
            reset()
            return .idle
        }
        guard !timerPending else { return .unchanged }
        guard let delay = nextDelay() else {
            guard !gaveUp else { return .unchanged }
            gaveUp = true
            return .gaveUp
        }
        timerPending = true
        return .schedule(delay: delay, attempt: attempt)
    }

    /// The queued timer ran, so a new one may be scheduled.
    mutating func timerFired() { timerPending = false }
}
