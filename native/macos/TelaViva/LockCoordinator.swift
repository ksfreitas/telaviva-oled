import Foundation

/// Turns an observed absence request into at most one native action, lock or screensaver, per request token, and reports each outcome.
/// Main thread only. Log lines never carry the token or any other identifier.
final class LockCoordinator {
    private let locker: SessionLocking
    private let starter: ScreensaverStarting
    private let saverActive: () -> Void
    private let submit: (_ token: UInt64, _ ok: Bool, _ error: String?) -> Void
    private let log: (String) -> Void
    private var lastHandledToken: UInt64?

    /// `saverActive` runs before the ok result of a confirmed screensaver, so the core learns it is active first.
    init(locker: SessionLocking,
         starter: ScreensaverStarting,
         saverActive: @escaping () -> Void,
         submit: @escaping (_ token: UInt64, _ ok: Bool, _ error: String?) -> Void,
         log: @escaping (String) -> Void) {
        self.locker = locker
        self.starter = starter
        self.saverActive = saverActive
        self.submit = submit
        self.log = log
    }

    /// Acts only on a requested observation with a token different from the last handled one.
    /// The token is remembered before the lock starts, so repeats while it is pending do nothing.
    /// A false request or a nil token does nothing and keeps the last handled token.
    /// Action "screensaver" starts the OS screensaver; any other value, including nil, locks the session.
    func observe(requested: Bool, token: UInt64?, action: String? = nil) {
        guard requested, let token, token != lastHandledToken else { return }
        lastHandledToken = token
        if action == "screensaver" {
            starter.startNow { [saverActive, submit, log] outcome in
                switch outcome {
                case .running:
                    saverActive()
                    submit(token, true, nil)
                    log("screensaver confirmed")
                case .unavailable:
                    submit(token, false, "unavailable")
                    log("screensaver failed: unavailable")
                case .notConfirmed:
                    submit(token, false, "not_confirmed")
                    log("screensaver failed: not confirmed")
                }
            }
            return
        }
        locker.lockNow { [submit, log] outcome in
            switch outcome {
            case .locked:
                submit(token, true, nil)
                log("lock confirmed")
            case .unavailable:
                submit(token, false, "unavailable")
                log("lock failed: unavailable")
            case .notConfirmed:
                submit(token, false, "not_confirmed")
                log("lock failed: not confirmed")
            }
        }
    }
}
