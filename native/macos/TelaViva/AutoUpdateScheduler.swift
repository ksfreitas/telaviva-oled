import Foundation

// Background update check: the preference, the timing rules and a one-shot scheduler.
// Kept free of SwiftUI, Theme and StatusKind so the standalone tests can compile it with swiftc.

/// The switch and the last attempt time, as the scheduler reads and writes them.
protocol UpdatePreferences: AnyObject {
    var isEnabled: Bool { get set }
    /// When the last attempt started. It is stored before the request, so a restart does not repeat it.
    var lastAttempt: Date? { get set }
}

/// Stores the preferences in UserDefaults. An unset switch reads as on.
final class UserDefaultsUpdatePreferences: UpdatePreferences {
    private static let enabledKey = "autoUpdateCheck"
    private static let lastAttemptKey = "lastUpdateAttempt"

    private let defaults: UserDefaults

    init(defaults: UserDefaults = .standard) {
        self.defaults = defaults
        // Registration is only a fallback: a stored value always wins.
        defaults.register(defaults: [UserDefaultsUpdatePreferences.enabledKey: true])
    }

    var isEnabled: Bool {
        get { defaults.bool(forKey: UserDefaultsUpdatePreferences.enabledKey) }
        set { defaults.set(newValue, forKey: UserDefaultsUpdatePreferences.enabledKey) }
    }

    var lastAttempt: Date? {
        get { defaults.object(forKey: UserDefaultsUpdatePreferences.lastAttemptKey) as? Date }
        set {
            if let newValue {
                defaults.set(newValue, forKey: UserDefaultsUpdatePreferences.lastAttemptKey)
            } else {
                defaults.removeObject(forKey: UserDefaultsUpdatePreferences.lastAttemptKey)
            }
        }
    }
}

/// Keeps the preferences in memory. Used by the tests.
final class InMemoryUpdatePreferences: UpdatePreferences {
    var isEnabled: Bool
    var lastAttempt: Date?

    init(isEnabled: Bool = true, lastAttempt: Date? = nil) {
        self.isEnabled = isEnabled
        self.lastAttempt = lastAttempt
    }
}

/// Timing rules for the background check. Pure: the caller passes the current time.
enum AutoUpdatePolicy {
    /// Minimum time between two attempts, whether they succeed or not.
    static let interval: TimeInterval = 6 * 3600

    /// True when an attempt should run now. A switched-off check is never due.
    static func isDue(enabled: Bool, lastAttempt: Date?, now: Date) -> Bool {
        guard enabled else { return false }
        guard let lastAttempt else { return true }
        // A clock moved back must not postpone the check, so it counts as due.
        guard now >= lastAttempt else { return true }
        return now.timeIntervalSince(lastAttempt) >= interval
    }

    /// Seconds from `now` until the next attempt, between 0 and `interval`. Returns 0 when due, ignoring the switch.
    static func delay(lastAttempt: Date?, now: Date) -> TimeInterval {
        guard let lastAttempt, now >= lastAttempt else { return 0 }
        let remaining = interval - now.timeIntervalSince(lastAttempt)
        return min(max(remaining, 0), interval)
    }
}

/// Arms one one-shot timer for the next background check. When it fires, runs the check if due and arms the next one.
@MainActor
final class AutoUpdateScheduler {
    typealias Cancel = () -> Void
    typealias Schedule = (TimeInterval, @escaping @MainActor () -> Void) -> Cancel

    private let preferences: UpdatePreferences
    private let now: () -> Date
    private let schedule: Schedule
    private let performCheck: @MainActor () -> Void
    /// Cancels the single pending timer, if there is one.
    private var pending: Cancel?

    init(preferences: UpdatePreferences,
         now: @escaping () -> Date = Date.init,
         schedule: @escaping Schedule = AutoUpdateScheduler.foundationSchedule,
         performCheck: @escaping @MainActor () -> Void) {
        self.preferences = preferences
        self.now = now
        self.schedule = schedule
        self.performCheck = performCheck
    }

    /// The switch as the preferences store it. Turning it on arms the timer; turning it off cancels it.
    var isEnabled: Bool {
        get { preferences.isEnabled }
        set {
            guard newValue != preferences.isEnabled else { return }
            preferences.isEnabled = newValue
            reschedule()
        }
    }

    /// Arms the first timer. Safe to call more than once: the earlier timer is cancelled.
    func start() {
        reschedule()
    }

    /// A one-shot Timer on the main run loop, with a 60 s tolerance so the system can group wakeups.
    nonisolated static func foundationSchedule(_ delay: TimeInterval,
                                               _ action: @escaping @MainActor () -> Void) -> Cancel {
        let timer = Timer(timeInterval: delay, repeats: false) { _ in
            MainActor.assumeIsolated { action() }
        }
        timer.tolerance = 60
        RunLoop.main.add(timer, forMode: .common)
        return { timer.invalidate() }
    }

    private func reschedule() {
        pending?()
        pending = nil
        guard preferences.isEnabled else { return }
        let delay = AutoUpdatePolicy.delay(lastAttempt: preferences.lastAttempt, now: now())
        pending = schedule(delay) { [weak self] in
            self?.fire()
        }
    }

    private func fire() {
        pending = nil
        guard preferences.isEnabled else { return }
        let current = now()
        if AutoUpdatePolicy.isDue(enabled: true, lastAttempt: preferences.lastAttempt, now: current) {
            // Store the attempt before the request, so a restart does not send a second one.
            preferences.lastAttempt = current
            performCheck()
        }
        reschedule()
    }
}
