import Combine
import Foundation
import SwiftUI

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

    private let core: CoreBridge
    private let controls: ManualMonitorControls
    private var session: Session?

    init(core: CoreBridge, controls: ManualMonitorControls) {
        self.core = core
        self.controls = controls
    }

    /// Starts a session for one monitor. Returns the brightness the slider starts from, or nil when the session cannot
    /// start: another session is open, or the core refused the command.
    func begin(monitor: CoreMonitor) -> Int? {
        dispatchPrecondition(condition: .onQueue(.main))
        guard session == nil else { return nil }
        // A monitor whose brightness is unknown starts from 50, as the Windows page does.
        let current = controls.displayValue(monitor: monitor, feature: .brightness) ?? monitor.brightness?.value ?? 50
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

/// The point sheet to show: one monitor, one numeric sensor, and whether the point is taken at the current light or typed.
struct SensorPointTarget: Identifiable, Equatable {
    enum Mode: Equatable {
        case currentLight
        case typed
    }

    let monitorID: String
    let sensorID: String
    let mode: Mode

    var id: String { "\(monitorID)|\(sensorID)|\(mode)" }
}

/// A localized text with its "{0}", "{1}" and so on placeholders replaced in order.
private func filledText(_ key: String, locale: String?, _ values: String...) -> String {
    var text = AppText.string(key, locale: locale)
    for (index, value) in values.enumerated() {
        text = text.replacingOccurrences(of: "{\(index)}", with: value)
    }
    return text
}

/// The sensor part of the Automatic brightness page, shown while the brightness source is the sensor: each monitor with
/// its sensor, its saved points and its status, and the point sheet.
struct SensorMappingView: View {
    @ObservedObject var core: CoreBridge
    /// Nil leaves "Use the current light" disabled. Typed points need no session.
    let sensorPoint: SensorPointController?
    let locale: String?
    let openSensors: () -> Void

    @State var pointTarget: SensorPointTarget? = nil

    private var numericSensors: [SensorItem] { core.snapshot.settings?.sensors?.sensorsOfKind(.numeric) ?? [] }
    private var monitors: [CoreMonitor] { core.snapshot.monitors ?? [] }

    var body: some View {
        Section(AppText.string("ambient.monitors.title", locale: locale)) {
            if numericSensors.isEmpty {
                Text(AppText.string("ambient.sensor.noSensor", locale: locale))
                    .foregroundStyle(.secondary)
                Button(AppText.string("sensors.openPage", locale: locale), action: openSensors)
            } else {
                if monitors.isEmpty {
                    Text(AppText.string("ambient.monitors.none", locale: locale))
                        .foregroundStyle(.secondary)
                }
                ForEach(monitors) { monitor in
                    monitorRows(monitor)
                }
            }
        }
        .sheet(item: $pointTarget, onDismiss: { sensorPoint?.end(restoreBrightness: true) }) { target in
            SensorPointSheet(core: core, sensorPoint: sensorPoint, target: target, locale: locale,
                             close: { pointTarget = nil })
        }
    }

    /// One monitor: its sensor picker, saved points, the two add buttons and the status line. A monitor whose brightness
    /// cannot be matched shows only why.
    @ViewBuilder
    private func monitorRows(_ monitor: CoreMonitor) -> some View {
        if monitor.follow == "unsupported" || monitor.follow == "unstable" {
            HStack {
                Text(monitor.name)
                Spacer()
                Text(AppText.string(monitor.follow == "unstable" ? "ambient.status.unstable" : "ambient.status.unsupported",
                                    locale: locale))
                    .foregroundStyle(.secondary)
            }
        } else {
            Text(monitor.name)
                .fontWeight(.semibold)
            Picker(AppText.string("ambient.sensor.picker", locale: locale), selection: sensorBinding(monitor)) {
                Text(AppText.string("sensors.none", locale: locale)).tag(String?.none)
                ForEach(numericSensors, id: \.id) { sensor in
                    Text(sensor.name).tag(Optional(sensor.id))
                }
            }
            if let sensorID = chosenSensorID(monitor) {
                Text(AppText.string("ambient.sensor.points", locale: locale))
                    .font(.caption).foregroundStyle(.secondary)
                ForEach(curve(monitor, sensorID: sensorID), id: \.value) { point in
                    pointRow(point, monitor: monitor, sensorID: sensorID)
                }
                HStack {
                    Button(AppText.string("ambient.sensor.useLight", locale: locale)) {
                        pointTarget = SensorPointTarget(monitorID: monitor.id, sensorID: sensorID, mode: .currentLight)
                    }
                    .disabled(sensorPoint == nil || monitor.generation == nil)
                    Button(AppText.string("ambient.sensor.addValue", locale: locale)) {
                        pointTarget = SensorPointTarget(monitorID: monitor.id, sensorID: sensorID, mode: .typed)
                    }
                }
            }
            if let key = SensorBrightnessText.statusKey(sensorFollow: monitor.sensorFollow, followActive: monitor.followActive) {
                StatusLabel(kind: sensorStatusKind(monitor), text: AppText.string(key, locale: locale))
            }
        }
    }

    /// One saved point: its text and Remove, which takes the point off the curve and saves the sensors object.
    private func pointRow(_ point: SensorCurvePoint, monitor: CoreMonitor, sensorID: String) -> some View {
        let text = filledText("ambient.sensor.point", locale: locale, SensorSettings.numberText(point.value), String(point.brightness))
        let removeTitle = AppText.string("calibration.remove", locale: locale)
        return HStack {
            Text(text)
                .monospacedDigit()
            Spacer()
            Button(removeTitle) {
                guard var sensors = core.snapshot.settings?.sensors else { return }
                sensors.removeCurvePoint(monitorID: monitor.id, sensorID: sensorID, value: point.value)
                core.updateSensors(sensors)
            }
            .accessibilityLabel("\(removeTitle) \(text)")
        }
    }

    /// The sensor a monitor takes its brightness from, or nil.
    private func chosenSensorID(_ monitor: CoreMonitor) -> String? {
        core.snapshot.settings?.sensors?.monitors[monitor.id]?.sensorID
    }

    /// The monitor's saved points for one sensor, sorted by value.
    private func curve(_ monitor: CoreMonitor, sensorID: String) -> [SensorCurvePoint] {
        core.snapshot.settings?.sensors?.curve(monitorID: monitor.id, sensorID: sensorID) ?? []
    }

    /// The picker's binding: choosing a sensor keeps the monitor's other sensor's points, as the core keeps them.
    private func sensorBinding(_ monitor: CoreMonitor) -> Binding<String?> {
        Binding(
            get: { chosenSensorID(monitor) },
            set: { newValue in
                guard var sensors = core.snapshot.settings?.sensors else { return }
                sensors.setMonitorSensor(monitorID: monitor.id, sensorID: newValue)
                core.updateSensors(sensors)
            }
        )
    }

    /// The status dot of a monitor's sensor: following is positive, a fallback warns, the other states are neutral.
    private func sensorStatusKind(_ monitor: CoreMonitor) -> StatusKind {
        switch monitor.sensorFollow {
        case "following": return .ok
        case "fallback": return .warning
        default: return .neutral
        }
    }
}

/// The point sheet. At the current light the sheet holds the monitor's brightness under its slider and shows the sensor's
/// live value; Save stores the point and ends the session without restoring, while Cancel, Escape and a dismissal restore
/// the brightness first. Typed, two fields add a point and no session starts.
struct SensorPointSheet: View {
    @ObservedObject var core: CoreBridge
    let sensorPoint: SensorPointController?
    let target: SensorPointTarget
    let locale: String?
    let close: () -> Void

    @State var brightness: Double = 50
    @State var valueText = ""
    @State var brightnessText = "50"

    private var isCurrent: Bool { target.mode == .currentLight }
    private var monitor: CoreMonitor? { core.snapshot.monitors?.first(where: { $0.id == target.monitorID }) }
    private var curve: [SensorCurvePoint] {
        core.snapshot.settings?.sensors?.curve(monitorID: target.monitorID, sensorID: target.sensorID) ?? []
    }
    private var liveValue: Double? { core.snapshot.sensors?.numericValue(of: target.sensorID) }

    /// The value the point takes: the live reading at the current light, or the typed number.
    private var pointValue: Double? { isCurrent ? liveValue : SensorSettings.parseNumber(valueText) }

    /// The brightness the point takes: the slider, or the typed whole number from 1 to 100.
    private var pointBrightness: Int? {
        if isCurrent {
            return Int(brightness.rounded())
        }
        guard let typed = Int(brightnessText.trimmingCharacters(in: .whitespaces)),
              (SensorSettings.minBrightness...SensorSettings.maxBrightness).contains(typed) else {
            return nil
        }
        return typed
    }

    /// Save needs a value the sensor can take and a point the curve accepts.
    private var canSave: Bool {
        guard let value = pointValue, let level = pointBrightness,
              let sensors = core.snapshot.settings?.sensors else {
            return false
        }
        return sensors.canAddCurvePoint(monitorID: target.monitorID, sensorID: target.sensorID, value: value, brightness: level)
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            Text(AppText.string(isCurrent ? "sensorPoint.currentTitle" : "sensorPoint.typeTitle", locale: locale))
                .font(.headline)
            Text(AppText.string(isCurrent ? "sensorPoint.currentHelp" : "sensorPoint.typeHelp", locale: locale))
                .font(.caption).foregroundStyle(.secondary)
            if isCurrent {
                currentFields
            } else {
                typedFields
            }
            if curve.count >= SensorSettings.maxPointsPerCurve {
                Text(AppText.string("sensorPoint.full", locale: locale))
                    .foregroundStyle(.secondary)
            }
            HStack {
                Spacer()
                Button(AppText.string("sensors.cancel", locale: locale)) {
                    sensorPoint?.end(restoreBrightness: true)
                    close()
                }
                .keyboardShortcut(.cancelAction)
                Button(AppText.string("sensorPoint.save", locale: locale)) { save() }
                    .keyboardShortcut(.defaultAction)
                    .disabled(!canSave)
            }
        }
        .padding(24)
        .frame(width: 420)
        .onAppear { begin() }
        .onChange(of: brightness) { _, newValue in
            sensorPoint?.setBrightness(Int(newValue.rounded()))
        }
    }

    /// The live sensor value and the brightness slider that sets the monitor while the sheet is open.
    private var currentFields: some View {
        VStack(alignment: .leading, spacing: 8) {
            if let value = liveValue {
                Text(filledText("sensorPoint.valueNow", locale: locale, SensorSettings.numberText(value)))
                    .foregroundStyle(.secondary)
            } else {
                Text(AppText.string("sensorPoint.noValue", locale: locale))
                    .foregroundStyle(.secondary)
            }
            HStack {
                Slider(value: $brightness, in: 1...100) {
                    Text(AppText.string("sensorPoint.brightness", locale: locale))
                }
                Text("\(Int(brightness.rounded()))%")
                    .monospacedDigit()
                    .foregroundStyle(.secondary)
            }
        }
    }

    /// The two typed fields: the sensor value and the brightness it should set.
    private var typedFields: some View {
        VStack(alignment: .leading, spacing: 8) {
            TextField(AppText.string("sensorPoint.value", locale: locale), text: $valueText)
            TextField(AppText.string("sensorPoint.brightness", locale: locale), text: $brightnessText)
        }
    }

    /// Starts the calibration session for a point at the current light. When it cannot start, the sheet closes.
    private func begin() {
        guard isCurrent else { return }
        guard let controller = sensorPoint, let current = monitor, let start = controller.begin(monitor: current) else {
            close()
            return
        }
        brightness = Double(start)
    }

    /// Stores the point. At the current light the session then ends without restoring, so the monitor keeps the slider's
    /// brightness. The sheet stays open when the point is refused or the core does not accept the write.
    private func save() {
        guard let value = pointValue, let level = pointBrightness, var sensors = core.snapshot.settings?.sensors else {
            return
        }
        guard sensors.addCurvePoint(monitorID: target.monitorID, sensorID: target.sensorID, value: value, brightness: level),
              core.updateSensors(sensors) else {
            return
        }
        if isCurrent {
            sensorPoint?.end(restoreBrightness: false)
        }
        close()
    }
}
