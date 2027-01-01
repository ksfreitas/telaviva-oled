import Foundation

// The sensor point session: cancelling restores the brightness the monitor had before the session and then ends the
// calibration, saving ends it without restoring, and ending again does nothing. The core and the controls are fakes that
// record their calls in one log, so the order of the calls is checked too.

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else { fatalError("SensorPointControllerTests: \(message)") }
}

/// The calls made on the fakes, in order.
private final class EventLog {
    private(set) var events: [String] = []

    func record(_ event: String) {
        events.append(event)
    }
}

/// Records the calibration switch. `accepts` false makes the core refuse the command.
private final class FakeCore: SensorPointCore {
    let log: EventLog
    var accepts = true

    init(log: EventLog) {
        self.log = log
    }

    func submitSensorCalibration(monitorID: String, active: Bool) -> Bool {
        log.record(active ? "calibration on" : "calibration off")
        return accepts
    }
}

/// Records the writes of a level. `shownValue` is what the monitor shows before a session starts.
private final class FakeControls: SensorPointControls {
    let log: EventLog
    let shownValue: Double?

    init(log: EventLog, shownValue: Double?) {
        self.log = log
        self.shownValue = shownValue
    }

    func displayValue(monitor: CoreMonitor, feature: HardwareKeyFeature) -> Double? {
        shownValue
    }

    func setValue(_ value: Double, monitor: CoreMonitor, feature: HardwareKeyFeature) {
        log.record("set \(Int(value))")
    }
}

@main
private struct SensorPointControllerTests {
    static func main() {
        cancelRestoresTheRememberedLevelThenEndsCalibration()
        saveEndsCalibrationWithoutRestoring()
        endWithoutSessionDoesNothing()
        sessionRulesHold()
        unknownBrightnessStartsNoSession()
        print("Sensor point controller tests passed")
    }

    /// A monitor for the tests, decoded from the core's JSON shape.
    private static func makeMonitor() -> CoreMonitor {
        let json = Data(#"{"id":"monitor-a","name":"Desk"}"#.utf8)
        guard let monitor = try? JSONDecoder().decode(CoreMonitor.self, from: json) else {
            fatalError("SensorPointControllerTests: the monitor did not decode")
        }
        return monitor
    }

    private static func makeController(log: EventLog, shownValue: Double?, core: FakeCore? = nil) -> SensorPointController {
        SensorPointController(core: core ?? FakeCore(log: log), controls: FakeControls(log: log, shownValue: shownValue))
    }

    /// Cancel writes the level the monitor had before the session, after the slider's level, and only then turns the
    /// calibration off. A second end writes and sends nothing.
    private static func cancelRestoresTheRememberedLevelThenEndsCalibration() {
        let log = EventLog()
        let controller = makeController(log: log, shownValue: 30)
        expect(controller.begin(monitor: makeMonitor()) == 30, "the slider starts from the monitor's level")
        controller.setBrightness(55)
        controller.end(restoreBrightness: true)
        expect(log.events == ["calibration on", "set 55", "set 30", "calibration off"],
               "cancel writes the remembered level, then ends the calibration")
        controller.end(restoreBrightness: true)
        expect(log.events.count == 4, "a second end does nothing")
    }

    /// Save ends the session without a restoring write, so the monitor keeps the slider's level.
    private static func saveEndsCalibrationWithoutRestoring() {
        let log = EventLog()
        let controller = makeController(log: log, shownValue: 30)
        _ = controller.begin(monitor: makeMonitor())
        controller.setBrightness(55)
        controller.end(restoreBrightness: false)
        expect(log.events == ["calibration on", "set 55", "calibration off"], "save ends the calibration without restoring")
        controller.end(restoreBrightness: false)
        expect(log.events.count == 3, "a second end after save does nothing")
    }

    /// Ending with no session open writes nothing and sends no calibration switch.
    private static func endWithoutSessionDoesNothing() {
        let log = EventLog()
        let controller = makeController(log: log, shownValue: 40)
        controller.end(restoreBrightness: true)
        expect(log.events.isEmpty, "ending with no session sends nothing")
    }

    /// A session starts once, an unchanged level is not sent again, and a refused core starts nothing.
    private static func sessionRulesHold() {
        let log = EventLog()
        let controller = makeController(log: log, shownValue: 40)
        _ = controller.begin(monitor: makeMonitor())
        expect(controller.begin(monitor: makeMonitor()) == nil, "a second session cannot start while one is open")
        controller.setBrightness(40)
        expect(log.events == ["calibration on"], "a level equal to the one applied is not sent again")
        controller.end(restoreBrightness: false)

        let refusedLog = EventLog()
        let refusingCore = FakeCore(log: refusedLog)
        refusingCore.accepts = false
        let refusing = makeController(log: refusedLog, shownValue: 40, core: refusingCore)
        expect(refusing.begin(monitor: makeMonitor()) == nil, "a refused core starts no session")
        refusing.setBrightness(70)
        expect(refusedLog.events == ["calibration on"], "no level is written without a session")
    }

    /// A monitor whose brightness is unknown cannot use the current light: no session starts, and nothing is sent, so Cancel
    /// never has an unknown level to restore. A known brightness from the controls allows the session.
    private static func unknownBrightnessStartsNoSession() {
        let log = EventLog()
        let unknown = makeController(log: log, shownValue: nil)
        expect(!unknown.hasKnownBrightness(monitor: makeMonitor()), "a monitor with no known brightness cannot use the current light")
        expect(unknown.begin(monitor: makeMonitor()) == nil, "no session starts without a known brightness")
        expect(log.events.isEmpty, "no calibration switch or level is sent for an unknown brightness")

        let known = makeController(log: log, shownValue: 30)
        expect(known.hasKnownBrightness(monitor: makeMonitor()), "a shown brightness is known")
    }
}
