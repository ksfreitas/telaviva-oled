// Starts the OS screensaver as the screensaver absence action. The start uses only public launch API;
// the confirmation comes from the didstart notification (signalStarted) or from the existing running query.

import AppKit
import Foundation

enum ScreensaverOutcome: Equatable {
    /// The screensaver was confirmed running, by the didstart signal or by the running query.
    case running
    /// The engine bundle is missing, or the launch call reported an error.
    case unavailable
    /// Nothing confirmed the start within the confirmation window.
    case notConfirmed
}

protocol ScreensaverStarting {
    /// Starts the OS screensaver; completes exactly once, on the main queue.
    func startNow(completion: @escaping (ScreensaverOutcome) -> Void)
}

/// Opens ScreenSaverEngine.app and confirms the start by the didstart signal or by polling the running query.
/// Main thread only.
final class ScreensaverStarter: ScreensaverStarting {
    private let engineURL: URL
    private let bundleExists: (URL) -> Bool
    private let launch: (URL, @escaping (Bool) -> Void) -> Void
    private let isRunning: () -> Bool?
    private let confirmWithin: TimeInterval
    private let pollInterval: TimeInterval
    private let now: () -> TimeInterval
    /// The attempt waiting for confirmation, if any. `signalStarted()` confirms it.
    private var pending: ScreensaverAttempt?

    /// `now` is a monotonic clock in seconds, as in `SessionLocker`, so a clock step cannot end the window early.
    /// Tests inject the closures to drive the window without sleeping.
    init(engineURL: URL = URL(fileURLWithPath: "/System/Library/CoreServices/ScreenSaverEngine.app"),
         bundleExists: @escaping (URL) -> Bool = ScreensaverStarter.bundleExistsOnDisk,
         launch: @escaping (URL, @escaping (Bool) -> Void) -> Void = ScreensaverStarter.openEngine,
         isRunning: @escaping () -> Bool? = { nil },
         confirmWithin: TimeInterval = 3,
         pollInterval: TimeInterval = 0.1,
         now: @escaping () -> TimeInterval = SessionLocker.monotonicNow) {
        self.engineURL = engineURL
        self.bundleExists = bundleExists
        self.launch = launch
        self.isRunning = isRunning
        self.confirmWithin = confirmWithin
        self.pollInterval = pollInterval
        self.now = now
    }

    /// Whether the bundle exists on disk.
    static func bundleExistsOnDisk(_ url: URL) -> Bool {
        FileManager.default.fileExists(atPath: url.path)
    }

    /// Opens the application through the public launch API. The completion receives success on the main queue.
    static func openEngine(_ url: URL, _ completion: @escaping (Bool) -> Void) {
        NSWorkspace.shared.openApplication(at: url, configuration: NSWorkspace.OpenConfiguration()) { _, error in
            DispatchQueue.main.async { completion(error == nil) }
        }
    }

    /// A missing bundle completes unavailable on a later main-queue turn and launches nothing.
    func startNow(completion: @escaping (ScreensaverOutcome) -> Void) {
        let attempt = ScreensaverAttempt(completion: completion)
        guard bundleExists(engineURL) else {
            DispatchQueue.main.async { attempt.finish(.unavailable) }
            return
        }
        pending = attempt
        launch(engineURL) { launched in
            // A failed launch ends the attempt; a successful one waits for confirmation.
            if !launched { attempt.finish(.unavailable) }
        }
        let startedAt = now()
        // The first poll runs on the next main-queue turn, so completion never re-enters the caller.
        DispatchQueue.main.async { self.poll(attempt, startedAt: startedAt) }
    }

    /// Confirms a pending start. Called from the didstart notification. Returns true when it finished an unfinished
    /// attempt with running, so the completion has already run; false when no unfinished start was pending.
    @discardableResult
    func signalStarted() -> Bool {
        guard let attempt = pending, !attempt.isFinished else { return false }
        attempt.finish(.running)
        return true
    }

    /// Polls on the main queue until the running query reports true or the window ends.
    /// Stops as soon as the attempt is finished by any path.
    private func poll(_ attempt: ScreensaverAttempt, startedAt: TimeInterval) {
        guard !attempt.isFinished else { return }
        if isRunning() == true {
            attempt.finish(.running)
        } else if now() - startedAt >= confirmWithin {
            attempt.finish(.notConfirmed)
        } else {
            DispatchQueue.main.asyncAfter(deadline: .now() + pollInterval) { self.poll(attempt, startedAt: startedAt) }
        }
    }
}

/// One start attempt. The launch callback, the poll and the didstart signal may all try to finish it;
/// the first outcome wins, so the completion runs exactly once. Main thread only.
private final class ScreensaverAttempt {
    private let completion: (ScreensaverOutcome) -> Void
    private(set) var isFinished = false

    init(completion: @escaping (ScreensaverOutcome) -> Void) {
        self.completion = completion
    }

    func finish(_ outcome: ScreensaverOutcome) {
        guard !isFinished else { return }
        isFinished = true
        completion(outcome)
    }
}
