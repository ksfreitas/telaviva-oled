// macos-screensaver-probe.swift
//
// Phase 0 spike T002 for specs/screensaver-on-absence (plan.md). Throw-away diagnostic.
//
// Read only: it writes no defaults, preferences or system settings. Its only side effects are
// the ScreenSaverEngine.app it asks NSWorkspace to open and the 30 seconds it runs.
//
// Usage: from specs/screensaver-on-absence/spikes/, run
//   swift macos-screensaver-probe.swift
//
// The screensaver appears on your screen. Move the mouse to end the screensaver. The script does
// not stop it; it exits by itself after 30 seconds.
//
// The screensaver-running query uses ScreenSaver.framework runtime selectors, which are not a
// documented SDK contract. A missing class, selector or return type prints nil.
//
// Record the output in specs/screensaver-on-absence/validation-phase0.md.

import AppKit
import Foundation
import ObjectiveC.runtime

let probeStart = Date()

func elapsedSeconds() -> Double {
    return Date().timeIntervalSince(probeStart)
}

func stamp() -> String {
    return String(format: "%8.3f s", elapsedSeconds())
}

func probeReturnType(_ method: Method) -> String {
    let type = method_copyReturnType(method)
    defer { free(type) }
    return String(cString: type)
}

// Same runtime-selector technique as native/macos/TelaViva/KeepAwakeController.swift (screenSaverIsRunning).
// Returns a query that yields nil when the class, selector or return type is unexpected.
func makeScreenSaverIsRunningQuery() -> () -> Bool? {
    guard Bundle(path: "/System/Library/Frameworks/ScreenSaver.framework")?.load() == true,
          let controllerClass = NSClassFromString("ScreenSaverController") else { return { nil } }
    let factorySelector = NSSelectorFromString("controller")
    let runningSelector = NSSelectorFromString("screenSaverIsRunning")
    guard let factoryMethod = class_getClassMethod(controllerClass, factorySelector),
          let runningMethod = class_getInstanceMethod(controllerClass, runningSelector),
          probeReturnType(factoryMethod) == "@",
          probeReturnType(runningMethod) == "B" else { return { nil } }
    let factory = unsafeBitCast(method_getImplementation(factoryMethod),
                                to: (@convention(c) (AnyObject, Selector) -> Unmanaged<AnyObject>?).self)
    let isRunning = unsafeBitCast(method_getImplementation(runningMethod),
                                  to: (@convention(c) (AnyObject, Selector) -> Bool).self)
    guard let controller = factory(controllerClass, factorySelector)?.takeUnretainedValue() else { return { nil } }
    return { isRunning(controller, runningSelector) }
}

final class ScreenSaverProbe {
    private let isRunning = makeScreenSaverIsRunningQuery()
    private var observer: NSObjectProtocol?
    private var timer: Timer?
    private var lastStateText = ""
    private var launchRequestedAt: Double?
    private var firstTrueAt: Double?
    private var firstDidStartAt: Double?
    private var firstDidStopAt: Double?

    func run(durationSeconds: TimeInterval) {
        // a. Does the engine app exist?
        let enginePath = "/System/Library/CoreServices/ScreenSaverEngine.app"
        let exists = FileManager.default.fileExists(atPath: enginePath)
        print("[\(stamp())] ScreenSaverEngine.app exists: \(exists) (\(enginePath))")

        // b. Log screensaver and screen-lock notifications from the distributed notification center.
        observer = DistributedNotificationCenter.default().addObserver(forName: nil, object: nil, queue: .main) { [weak self] notification in
            self?.handle(notification)
        }

        // c. Launch the engine app through NSWorkspace and log the result or the error.
        let url = URL(fileURLWithPath: enginePath)
        launchRequestedAt = elapsedSeconds()
        print("[\(stamp())] requesting NSWorkspace.openApplication for ScreenSaverEngine.app")
        NSWorkspace.shared.openApplication(at: url, configuration: NSWorkspace.OpenConfiguration()) { app, error in
            if let error = error {
                print("[\(stamp())] openApplication failed: \(error.localizedDescription)")
            } else {
                print("[\(stamp())] openApplication succeeded (pid \(app?.processIdentifier ?? -1))")
            }
        }

        // d. Poll screenSaverIsRunning every 100 ms and log only changes.
        timer = Timer.scheduledTimer(withTimeInterval: 0.1, repeats: true) { [weak self] _ in
            self?.poll()
        }

        // e. Run the main run loop for the full duration, then summarise and exit.
        RunLoop.main.run(until: Date().addingTimeInterval(durationSeconds))
        timer?.invalidate()
        if let observer = observer {
            DistributedNotificationCenter.default().removeObserver(observer)
        }
        printSummary()
    }

    private func handle(_ notification: Notification) {
        let name = notification.name.rawValue
        guard name.hasPrefix("com.apple.screensaver.") || name.hasPrefix("com.apple.screenIs") else { return }
        let object = notification.object.map { String(describing: $0) } ?? "nil"
        let keys = notification.userInfo?.keys.map { String(describing: $0) }.sorted().joined(separator: ",") ?? "none"
        print("[\(stamp())] notification \(name) object=\(object) userInfoKeys=\(keys)")
        if name.hasSuffix("didstart") && firstDidStartAt == nil {
            firstDidStartAt = elapsedSeconds()
        }
        if name.hasSuffix("didstop") && firstDidStopAt == nil {
            firstDidStopAt = elapsedSeconds()
        }
    }

    private func poll() {
        let state = isRunning()
        var text = "nil"
        if let value = state {
            text = value ? "true" : "false"
        }
        guard text != lastStateText else { return }
        lastStateText = text
        print("[\(stamp())] screenSaverIsRunning = \(text)")
        if state == true && firstTrueAt == nil {
            firstTrueAt = elapsedSeconds()
        }
    }

    private func printSummary() {
        func describe(_ seconds: Double?) -> String {
            guard let seconds = seconds else { return "never" }
            return String(format: "%.3f s", seconds)
        }
        let launch = launchRequestedAt ?? 0
        var firstTrueText = "never"
        if let trueAt = firstTrueAt {
            firstTrueText = String(format: "%.3f s (%.3f s after launch request)", trueAt, trueAt - launch)
        }
        print("")
        print("Summary:")
        print("  launch requested at: \(describe(launchRequestedAt))")
        print("  time to first screenSaverIsRunning true: \(firstTrueText)")
        print("  first didstart notification: \(describe(firstDidStartAt))")
        print("  first didstop notification: \(describe(firstDidStopAt))")
        print("Probe finished. If the screensaver is still on screen, move the mouse to end it.")
    }
}

let probe = ScreenSaverProbe()
probe.run(durationSeconds: 30)
