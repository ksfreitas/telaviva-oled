import Combine
import Foundation
import SwiftUI

/// The point sheet to show: one monitor, one numeric sensor, and whether the point is taken at the current light or typed.
/// `editing` is the saved point a typed sheet changes; nil for a new point.
struct SensorPointTarget: Identifiable, Equatable {
    enum Mode: Equatable {
        case currentLight
        case typed
    }

    let monitorID: String
    let sensorID: String
    let mode: Mode
    var editing: SensorCurvePoint? = nil

    var id: String {
        let edited = editing.map { "\($0.value)|\($0.brightness)" } ?? "new"
        return "\(monitorID)|\(sensorID)|\(mode)|\(edited)"
    }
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
                readingCaption(sensorID: sensorID)
                Text(AppText.string("ambient.sensor.points", locale: locale))
                    .font(.caption).foregroundStyle(.secondary)
                ForEach(curve(monitor, sensorID: sensorID), id: \.value) { point in
                    pointRow(point, monitor: monitor, sensorID: sensorID)
                }
                HStack {
                    Button(AppText.string("ambient.sensor.useLight", locale: locale)) {
                        pointTarget = SensorPointTarget(monitorID: monitor.id, sensorID: sensorID, mode: .currentLight)
                    }
                    .disabled(!canUseCurrentLight(monitor))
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
        let text = filledText("ambient.sensor.point", locale: locale,
                              SensorSettings.editText(point.value, language: AppText.resolvedLanguage(locale)),
                              String(point.brightness))
        let removeTitle = AppText.string("calibration.remove", locale: locale)
        let editTitle = AppText.string("ambient.sensor.edit", locale: locale)
        return HStack {
            Text(text)
                .monospacedDigit()
            Spacer()
            Button(editTitle) {
                pointTarget = SensorPointTarget(monitorID: monitor.id, sensorID: sensorID, mode: .typed, editing: point)
            }
            .accessibilityLabel("\(editTitle) \(text)")
            Button(removeTitle) {
                guard var sensors = core.snapshot.settings?.sensors else { return }
                sensors.removeCurvePoint(monitorID: monitor.id, sensorID: sensorID, value: point.value)
                core.updateSensors(sensors)
            }
            .accessibilityLabel("\(removeTitle) \(text)")
        }
    }

    /// "Use the current light" needs a point session and a brightness the monitor reports. Without a known brightness, Cancel
    /// would have no level to restore, so the action stays off.
    private func canUseCurrentLight(_ monitor: CoreMonitor) -> Bool {
        guard let sensorPoint, monitor.generation != nil else { return false }
        return sensorPoint.hasKnownBrightness(monitor: monitor)
    }

    /// The sensor a monitor takes its brightness from, or nil.
    private func chosenSensorID(_ monitor: CoreMonitor) -> String? {
        core.snapshot.settings?.sensors?.monitors[monitor.id]?.sensorID
    }

    /// The live reading of the monitor's light sensor, under its picker: the number the sensor reads, formatted as the Sensors
    /// page formats it, or otherwise the status text the Sensors page shows for it.
    private func readingCaption(sensorID: String) -> some View {
        let text: String
        switch SensorReadingLine.choose(sensorID: sensorID, in: core.snapshot.sensors) {
        case .number(let number):
            text = filledText("ambient.sensor.reading", locale: locale,
                              SensorSettings.editText(number, language: AppText.resolvedLanguage(locale)))
        case .status(let value):
            text = SensorDisplay.valueText(value, kind: .numeric, locale: locale)
        }
        return Text(text)
            .font(.caption).foregroundStyle(.secondary).monospacedDigit()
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
    /// The title key: a point at the current light, a new typed point, or a saved point being edited.
    private var titleKey: String {
        if isCurrent { return "sensorPoint.currentTitle" }
        return target.editing == nil ? "sensorPoint.typeTitle" : "sensorPoint.editTitle"
    }
    private var monitor: CoreMonitor? { core.snapshot.monitors?.first(where: { $0.id == target.monitorID }) }
    private var curve: [SensorCurvePoint] {
        core.snapshot.settings?.sensors?.curve(monitorID: target.monitorID, sensorID: target.sensorID) ?? []
    }
    private var liveValue: Double? { core.snapshot.sensors?.numericValue(of: target.sensorID) }

    /// The value the point takes: the live reading at the current light, or the typed number.
    private var pointValue: Double? {
        isCurrent ? liveValue : SensorSettings.parseNumber(valueText, language: AppText.resolvedLanguage(locale))
    }

    /// The brightness the point takes: the slider, or the typed whole number from 1 to 100.
    private var pointBrightness: Int? {
        if isCurrent {
            return Int(brightness.rounded())
        }
        return SensorSettings.parseBrightness(brightnessText)
    }

    /// Save needs a value the sensor can take and a point the curve accepts.
    private var canSave: Bool {
        guard let value = pointValue, let level = pointBrightness,
              let sensors = core.snapshot.settings?.sensors else {
            return false
        }
        if let editing = target.editing {
            return sensors.canReplaceCurvePoint(monitorID: target.monitorID, sensorID: target.sensorID,
                                                oldValue: editing.value, value: value, brightness: level)
        }
        return sensors.canAddCurvePoint(monitorID: target.monitorID, sensorID: target.sensorID, value: value, brightness: level)
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 16) {
            Text(AppText.string(titleKey, locale: locale))
                .font(.headline)
            Text(AppText.string(isCurrent ? "sensorPoint.currentHelp" : "sensorPoint.typeHelp", locale: locale))
                .font(.caption).foregroundStyle(.secondary)
            if isCurrent {
                currentFields
            } else {
                typedFields
            }
            if target.editing == nil, curve.count >= SensorSettings.maxPointsPerCurve {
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
                Text(filledText("sensorPoint.valueNow", locale: locale,
                                SensorSettings.editText(value, language: AppText.resolvedLanguage(locale))))
                    .foregroundStyle(.secondary)
                    .monospacedDigit()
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
        if let editing = target.editing {
            // A saved point is edited as typed text, in the app language's decimal separator so parseNumber reads it back.
            valueText = SensorSettings.editText(editing.value, language: AppText.resolvedLanguage(locale))
            brightnessText = String(editing.brightness)
        }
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
        let changed: Bool
        if let editing = target.editing {
            changed = sensors.replaceCurvePoint(monitorID: target.monitorID, sensorID: target.sensorID,
                                                oldValue: editing.value, value: value, brightness: level)
        } else {
            changed = sensors.addCurvePoint(monitorID: target.monitorID, sensorID: target.sensorID, value: value,
                                            brightness: level)
        }
        guard changed, core.updateSensors(sensors) else {
            return
        }
        if isCurrent {
            sensorPoint?.end(restoreBrightness: false)
        }
        close()
    }
}
