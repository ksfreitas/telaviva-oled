/// Maps the stored absence settings to what the Absence controls in Settings show, and says when they can be changed.
/// Pure, so the Settings view and the tests use the same rules.
enum AbsenceDraft {
    /// The wait shown when nothing usable is stored, in seconds.
    static let defaultDelay = 5.0

    /// A stored wait clamped to the slider range of 1 to 300 seconds. Nil and non-finite values load as the default.
    static func clampedDelay(_ stored: Double?) -> Double {
        guard let stored, stored.isFinite else { return defaultDelay }
        return min(max(stored, 1), 300)
    }

    /// "screensaver" stays as stored; any other stored value, or none, loads as "lock".
    static func normalizedAction(_ stored: String?) -> String {
        stored == "screensaver" ? "screensaver" : "lock"
    }

    /// The action and wait controls work only while the switch is on and presence protection is on.
    static func controlsEnabled(lockOnAbsence: Bool, presence: Bool) -> Bool {
        lockOnAbsence && presence
    }
}
