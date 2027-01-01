import Combine
import Foundation

/// What the point session needs from the core: the sensor calibration switch of one monitor. CoreBridge conforms.
protocol SensorPointCore: AnyObject {
    @discardableResult
    func submitSensorCalibration(monitorID: String, active: Bool) -> Bool
}

/// What the point session needs from the manual controls: the brightness a monitor shows and the write of a level.
/// ManualMonitorControls conforms.
protocol SensorPointControls: AnyObject {
    func displayValue(monitor: CoreMonitor, feature: HardwareKeyFeature) -> Double?
    func setValue(_ value: Double, monitor: CoreMonitor, feature: HardwareKeyFeature)
}

extension CoreBridge: SensorPointCore {}

extension ManualMonitorControls: SensorPointControls {}

/// The sensor point session. While a point is set at the current light, the point sheet's slider sets the monitor's
/// brightness and the core is told that the sensor calibration is on. Ending the session restores the brightness the
/// monitor had before it started (when asked), then turns the core's calibration off. Ending it again does nothing.
/// Main queue only.
final class SensorPointController: ObservableObject {
    private struct Session {
        let monitor: CoreMonitor
        /// The brightness before the session, restored when it ends with `restoreBrightness`.
        let remembered: Int
        /// The brightness last applied through the slider, so an unchanged level is not sent again.
        var applied: Int
    }

    private let core: SensorPointCore
    private let controls: SensorPointControls
    private var session: Session?

    init(core: SensorPointCore, controls: SensorPointControls) {
        self.core = core
        self.controls = controls
    }

    /// The brightness the monitor shows: the controls' value, or the core's last value. Nil when neither knows it.
    private func knownBrightness(of monitor: CoreMonitor) -> Double? {
        controls.displayValue(monitor: monitor, feature: .brightness) ?? monitor.brightness?.value
    }

    /// Whether a session can start from the monitor's brightness. "Use the current light" stays off while it is unknown.
    func hasKnownBrightness(monitor: CoreMonitor) -> Bool {
        dispatchPrecondition(condition: .onQueue(.main))
        return knownBrightness(of: monitor) != nil
    }

    /// Starts a session for one monitor. Returns the brightness the slider starts from, or nil when the session cannot
    /// start: another session is open, the monitor's brightness is unknown, or the core refused the command.
    func begin(monitor: CoreMonitor) -> Int? {
        dispatchPrecondition(condition: .onQueue(.main))
        guard session == nil, let current = knownBrightness(of: monitor) else { return nil }
        let remembered = min(100, max(0, Int(current.rounded())))
        guard core.submitSensorCalibration(monitorID: monitor.id, active: true) else { return nil }
        let start = min(100, max(1, remembered))
        session = Session(monitor: monitor, remembered: remembered, applied: start)
        return start
    }

    /// Shows a brightness on the monitor through the popup slider's path. Only while a session is open, and only when the
    /// level changes.
    func setBrightness(_ level: Int) {
        dispatchPrecondition(condition: .onQueue(.main))
        guard var open = session, level != open.applied else { return }
        open.applied = level
        session = open
        controls.setValue(Double(level), monitor: open.monitor, feature: .brightness)
    }

    /// Ends the session. With `restoreBrightness`, the monitor first gets back the brightness it had before the session;
    /// then the core's sensor calibration is turned off. Does nothing when no session is open.
    func end(restoreBrightness: Bool) {
        dispatchPrecondition(condition: .onQueue(.main))
        guard let open = session else { return }
        session = nil
        if restoreBrightness {
            controls.setValue(Double(open.remembered), monitor: open.monitor, feature: .brightness)
        }
        core.submitSensorCalibration(monitorID: open.monitor.id, active: false)
    }
}
