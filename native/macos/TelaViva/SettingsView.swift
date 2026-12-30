import SwiftUI
import Combine
import ServiceManagement
import AVFoundation
import AppKit

struct SettingsView: View {
    @ObservedObject var core: CoreBridge
    /// Tab selection shared with the menus; menus set it before showing the window.
    @ObservedObject var navigation: SettingsNavigation
    let updateChecker: UpdateChecker
    /// The automatic check's schedule and switch state; the About page shows the switch.
    let autoUpdate: AutoUpdateScheduler
    let installedVersion: String
    var requestHardwareKeyPermission: () -> Void = {
        (NSApp.delegate as? MenuBarController)?.requestHardwareKeyPermission()
    }
    var requestKeepAwakePermission: () -> Void = {
        (NSApp.delegate as? MenuBarController)?.requestKeepAwakePermission()
    }
    @ObservedObject var ambientAvailability: AmbientAvailability = AmbientAvailability()
    @ObservedObject var inferenceReport: InferenceDeviceSelection.Report
    var calibration: AmbientCalibrationController? = nil
    /// Nil leaves the built-in rows out. The Settings scene in App.swift passes `appDelegate.builtInControls`.
    var builtIn: BuiltInControls? = nil
    /// Nil leaves the Sensors page empty. The Settings scene in App.swift passes `appDelegate.sensorService`.
    var sensorService: SensorService? = nil
    /// Nil leaves "Use the current light" disabled. The Settings window and the Settings scene pass the controller they share.
    var sensorPoint: SensorPointController? = nil
    @State private var locale = "auto"
    @State private var presence = false
    @State private var alwaysOnCamera = false
    @State private var screensaver = false
    @State private var keepAwakeWithPresence = false
    @State private var lockOnAbsence = false
    /// Seconds the app waits after the display dims before it checks again and may lock the session.
    @State private var lockDelay = 5.0
    /// What the app does after the wait: "lock" or "screensaver".
    @State private var absenceAction = "lock"
    @State private var battery = true
    @State private var login = false
    @State private var hardwareKeys = false
    @State private var osdBrightness = true
    @State private var osdVolume = false
    @State private var brightnessKeyStep = 5.0
    @State private var volumeKeyStep = 5.0
    /// The threshold the slider shows: the monitored display's own value, synced from the snapshot, never the global draft.
    @State private var presenceMinBrightness = 20.0
    /// The minimum face confidence the slider shows: loaded from the stored setting, then the last value sent.
    @State private var faceConfidence = FaceConfidenceDraft()
    @State private var presentInterval = 10.0
    @State private var returnInterval = 0.5
    @State private var inferenceDevice = "auto"
    @State private var cameras: [AVCaptureDevice] = []
    @State private var didLoad = false
    @State private var showLoginItemError = false
    @State private var loginItemError = ""
    /// The camera the app uses now: the first remembered device that is connected, or nil for the system default.
    private var effectiveCameraID: String? {
        resolveCamera(history: core.snapshot.settings?.camera_history ?? [], connected: Set(cameras.map(\.uniqueID)))
    }
    /// The setter runs only for a user choice, never for a programmatic change, so a fallback is never persisted.
    private var cameraSelection: Binding<String?> {
        Binding(get: { effectiveCameraID }, set: { core.selectCamera($0) })
    }
    /// The monitored display the core resolved, or nil for Automatic. The setter runs only for a user choice.
    private var monitoredDisplaySelection: Binding<String?> {
        Binding(
            get: { core.snapshot.monitoredDisplay.automatic ? nil : core.snapshot.monitoredDisplay.id },
            set: { core.selectMonitoredDisplay($0) }
        )
    }
    /// Monitors listed in the protection section, from the latest core snapshot.
    private var connectedMonitors: [CoreMonitor] { core.snapshot.monitors ?? [] }
    /// The built-in row is listed only while the screen is protectable and available, like the popup card.
    private var showsBuiltInProtection: Bool {
        let bp = core.snapshot.builtinProtection
        return builtIn != nil && bp.protectable && bp.available
    }

    private func refreshCameras() {
        cameras = AVCaptureDevice.DiscoverySession(deviceTypes: [.builtInWideAngleCamera, .external], mediaType: .video, position: .unspecified).devices
    }

    /// The sidebar's selection. The list writes nil when the selected row is clicked again; the page stays as it is.
    private var sidebarSelection: Binding<SettingsTab?> {
        Binding(get: { navigation.tab }, set: { if let tab = $0 { navigation.tab = tab } })
    }

    /// A System Settings style split view: the page list in a sidebar the user can resize, the selected page beside it.
    private var settingsTabs: some View {
        // Pages read and write the drafts owned here; save() and load() stay in this view.
        NavigationSplitView(columnVisibility: .constant(.all)) {
            List(SettingsTab.allCases, id: \.self, selection: sidebarSelection) { tab in
                Label {
                    Text(AppText.string(tab.titleKey, locale: locale))
                } icon: {
                    SettingsSidebarTile(tab: tab)
                }
            }
            .listStyle(.sidebar)
            // Keep the toolbar removal before the column width: applied after it, the width is ignored and the
            // sidebar falls back to about 144 pt, truncating page titles such as "Automatic brightness".
            .toolbar(removing: .sidebarToggle)
            .navigationSplitViewColumnWidth(min: SettingsWindowLayout.sidebarMinimumWidth, ideal: SettingsWindowLayout.sidebarWidth, max: SettingsWindowLayout.sidebarMaximumWidth)
        } detail: {
            tabContent(navigation.tab)
                .navigationTitle(AppText.string(navigation.tab.titleKey, locale: locale))
        }
    }

    @ViewBuilder private func tabContent(_ tab: SettingsTab) -> some View {
        switch tab {
        case .general: generalTab
        case .protection: protectionTab
        case .keyboard: keyboardTab
        case .ambient:
            AmbientBrightnessView(core: core, availability: ambientAvailability, calibration: calibration,
                                  sensorPoint: sensorPoint, openSensors: { navigation.tab = .sensors })
        case .sensors:
            if let sensorService {
                SensorsView(core: core, service: sensorService)
            } else {
                EmptyView()
            }
        case .advanced: advancedTab
        case .about: AboutView(installedVersion: installedVersion, locale: locale, checker: updateChecker, autoUpdate: autoUpdate)
        }
    }

    private var settingsLifecycle: some View {
        settingsTabs
        .onAppear { refreshCameras(); load() }
        .onReceive(NotificationCenter.default.publisher(for: .cameraDeviceConnected)) { _ in refreshCameras() }
        .onReceive(NotificationCenter.default.publisher(for: .cameraDeviceDisconnected)) { _ in refreshCameras() }
        .onChange(of: core.snapshot.revision) { _, _ in if !didLoad { load() } }
        .onChange(of: core.snapshot.monitoredDisplay.id) { _, _ in syncPresenceMinBrightness() }
    }

    /// The update chain is split in two to keep the Swift type checker fast; settingUpdates adds the rest.
    private var settingUpdatesCore: some View {
        settingsLifecycle
        .onChange(of: locale) { _, _ in save() }
        .onChange(of: presence) { _, _ in save() }
        .onChange(of: hardwareKeys) { _, _ in save() }
        .onChange(of: osdBrightness) { _, _ in save() }
        .onChange(of: osdVolume) { _, _ in save() }
        .onChange(of: alwaysOnCamera) { _, _ in save() }
        .onChange(of: screensaver) { _, _ in save() }
        .onChange(of: keepAwakeWithPresence) { _, _ in save() }
    }

    private var settingUpdates: some View {
        settingUpdatesCore
        .onChange(of: lockOnAbsence) { _, _ in save() }
        .onChange(of: lockDelay) { _, _ in save() }
        .onChange(of: absenceAction) { _, _ in save() }
        .onChange(of: battery) { _, _ in save() }
        .onChange(of: presentInterval) { _, _ in save() }
        .onChange(of: returnInterval) { _, _ in save() }
        .onChange(of: brightnessKeyStep) { _, _ in save() }
        .onChange(of: volumeKeyStep) { _, _ in save() }
        .onChange(of: inferenceDevice) { _, _ in save() }
    }

    var body: some View {
        settingUpdates
        .alert(AppText.string("loginItemFailureTitle", locale: locale), isPresented: $showLoginItemError) {
            Button(AppText.string("ok", locale: locale), role: .cancel) { }
        } message: {
            Text(loginItemError)
        }
    }

    /// General tab: language and launch at login.
    private var generalTab: some View {
        Form {
            Section(AppText.string("general", locale: locale)) {
                Picker(AppText.string("language", locale: locale), selection: $locale) {
                    Text(AppText.string("systemLanguage", locale: locale)).tag("auto")
                    Text(AppText.string("english", locale: locale)).tag("en-US")
                    Text(AppText.string("portuguese", locale: locale)).tag("pt-BR")
                }
                Toggle(isOn: $login) {
                    Text(AppText.string("launch", locale: locale))
                    Text(AppText.string("launchHelp", locale: locale))
                }
                    .onChange(of: login) { oldValue, enabled in
                        guard didLoad else { return }
                        let storedValue = core.snapshot.settings?.launch_at_login ?? oldValue
                        guard enabled != storedValue else { return }
                        if let error = LoginItemController.setEnabled(enabled) {
                            login = oldValue
                            loginItemError = "\(AppText.string("loginItemFailure", locale: locale)) (\(error.localizedDescription))"
                            showLoginItemError = true
                        } else {
                            save()
                        }
                    }
            }
        }
        .formStyle(.grouped)
    }

    /// Keep-awake status dot: cyan only while the feature is in use, neutral for every other state.
    private var keepAwakeStatusKind: StatusKind {
        core.keepAwakeStatusKey == "keepAwake.status.active" ? .ok : .neutral
    }

    /// Keyboard-routing status dot: cyan only while routing is active, neutral for every other state.
    private var hardwareKeyStatusKind: StatusKind {
        core.hardwareKeyStatusKey == "hardwareKeys.status.enabled" ? .ok : .neutral
    }

    /// Protection tab: what dims the screens, the presence checks, keep awake, locking after absence, and which
    /// monitors are protected.
    private var protectionTab: some View {
        Form {
            Section {
                Toggle(isOn: $presence) {
                    Text(AppText.string(presenceIsCamera ? "presence" : "presenceAnySource", locale: locale))
                    Text(AppText.string(presenceIsCamera ? "presenceHelp" : "presenceHelpAnySource", locale: locale))
                }
                .help(AppText.string(presenceIsCamera ? "presenceHelp" : "presenceHelpAnySource", locale: locale))
                presenceSourceControls
                Toggle(isOn: $screensaver) {
                    Text(AppText.string("saver", locale: locale))
                    Text(AppText.string("saverHelp", locale: locale))
                }
            } header: {
                Text(AppText.string("protection.section.oled", locale: locale))
            }
            Section {
                if cameraOptionsOff {
                    Text(AppText.string("presenceSensor.cameraOnly", locale: locale))
                        .font(.caption).foregroundStyle(.secondary)
                }
                // Threshold below which the camera stays off; editable only while presence protection is on.
                VStack(alignment: .leading, spacing: 4) {
                    StepperRow(title: AppText.string("presenceMinBrightness", locale: locale), value: presenceMinBrightnessSelection,
                               range: Int(PresenceThreshold.minimumPercent)...Int(PresenceThreshold.maximumPercent), unit: "%")
                    if let name = monitoredDisplayName {
                        Text(AppText.string("presenceMinBrightness.forDisplay", locale: locale)
                            .replacingOccurrences(of: "{0}", with: name))
                            .font(.caption).foregroundStyle(.secondary)
                    }
                }
                .disabled(!presence || cameraOptionsOff)
                Picker(AppText.string("monitored.title", locale: locale), selection: monitoredDisplaySelection) {
                    Text(AppText.string("monitored.automatic", locale: locale)).tag(String?.none)
                    ForEach(connectedMonitors) { monitor in Text(monitor.name).tag(Optional(monitor.id)) }
                    if core.snapshot.builtinProtection.protectable && core.snapshot.builtinProtection.available {
                        Text(AppText.string("builtin.name", locale: locale)).tag(Optional(BuiltInProtectionController.displayID))
                    }
                }
                .disabled(cameraOptionsOff)
                Text(AppText.string("monitored.help", locale: locale))
                    .font(.caption).foregroundStyle(.secondary)
                Toggle(isOn: $battery) {
                    Text(AppText.string("battery", locale: locale))
                    Text(AppText.string("batteryHelp", locale: locale))
                }
                .disabled(cameraOptionsOff)
                checkIntervalRow.disabled(cameraOptionsOff)
                returnIntervalRow.disabled(cameraOptionsOff)
            } header: {
                Text(AppText.string("protection.section.presence", locale: locale))
            } footer: {
                Text(AppText.string("presenceMinBrightnessHelp", locale: locale))
            }
            Section {
                Toggle(AppText.string(presenceIsCamera ? "keepAwake.toggle" : "keepAwake.toggleAnySource", locale: locale),
                       isOn: $keepAwakeWithPresence)
                    .help(AppText.string(presenceIsCamera ? "keepAwake.help" : "keepAwake.helpAnySource", locale: locale))
                Text(AppText.string("keepAwake.monitoring", locale: locale))
                    .font(.caption).foregroundStyle(.secondary)
                // The dot follows keepAwakeStatusKind: cyan only while keep-awake is in use; every other state is neutral.
                StatusLabel(kind: keepAwakeStatusKind,
                            text: AppText.string(core.keepAwakeStatusKey, locale: locale))
                    .font(.caption)
                if core.keepAwakeStatusKey == "keepAwake.status.permission" {
                    HStack {
                        Button(AppText.string("keepAwake.requestPermission", locale: locale), action: requestKeepAwakePermission)
                        Button(AppText.string("keepAwake.openPrivacy", locale: locale)) {
                            if let url = URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility") {
                                NSWorkspace.shared.open(url)
                            }
                        }
                    }
                    .controlSize(.small)
                }
            } header: {
                Text(AppText.string("protection.section.keepAwake", locale: locale))
            }
            Section {
                // Acting after confirmed absence: lock the session or start the screensaver. Only meaningful while presence protection is on.
                Toggle(AppText.string("absence.toggle", locale: locale), isOn: $lockOnAbsence)
                    .disabled(!presence)
                Picker(AppText.string("absence.action", locale: locale), selection: $absenceAction) {
                    Text(AppText.string("absence.action.lock", locale: locale)).tag("lock")
                    Text(AppText.string("absence.action.screensaver", locale: locale)).tag("screensaver")
                }
                .disabled(!AbsenceDraft.controlsEnabled(lockOnAbsence: lockOnAbsence, presence: presence))
                StepperRow(title: AppText.string("absence.delay", locale: locale), value: $lockDelay,
                           range: 1...300, unit: "s")
                    .disabled(!AbsenceDraft.controlsEnabled(lockOnAbsence: lockOnAbsence, presence: presence))
            } header: {
                Text(AppText.string("absence.section", locale: locale))
            } footer: {
                Text(AppText.string(presenceIsCamera ? "absence.help" : "absence.helpAnySource", locale: locale))
            }
            Section {
                if connectedMonitors.isEmpty && !showsBuiltInProtection {
                    Text(AppText.string("protection.monitors.none", locale: locale))
                        .foregroundStyle(.secondary)
                }
                ForEach(connectedMonitors) { monitor in
                    Toggle(isOn: Binding(
                        get: { monitor.protected ?? true },
                        set: { setMonitorProtection(monitor.id, enabled: $0) }
                    )) {
                        Text(monitor.name)
                        Text(AppText.string("protection.monitor.subtitle", locale: locale))
                    }
                }
                if let builtIn, showsBuiltInProtection {
                    Toggle(AppText.string("builtin.name", locale: locale), isOn: Binding(
                        get: { core.snapshot.builtinProtection.protected },
                        set: { setMonitorProtection(BuiltInProtectionController.displayID, enabled: $0) }
                    ))
                    .help(AppText.string("builtin.protection.toggle.help", locale: locale))
                    // The option only matters while protection dims the built-in screen, so it is locked while protection is off.
                    VStack(alignment: .leading, spacing: 4) {
                        Toggle(AppText.string("builtin.protection.option.title", locale: locale), isOn: Binding(
                            get: { core.snapshot.settings?.builtinAutoBrightnessOffOnProtection ?? false },
                            set: { setBuiltInAutoBrightnessOption($0) }
                        ))
                        .disabled(!core.snapshot.builtinProtection.protected)
                        Text(AppText.string("builtin.protection.option.help", locale: locale))
                            .font(.caption).foregroundStyle(.secondary)
                        BuiltInNoticeLabel(protection: builtIn.protection, locale: locale)
                    }
                }
            } header: {
                Text(AppText.string("protection.monitors.title", locale: locale))
            } footer: {
                VStack(alignment: .leading, spacing: 4) {
                    Text(AppText.string("protection.monitors.help", locale: locale))
                }
            }
        }
        .formStyle(.grouped)
    }

    /// The presence source as the sensor settings hold it. A snapshot without sensors reads as the camera.
    private var presenceSource: SensorPresenceSource { core.snapshot.settings?.sensors?.presenceSource ?? .camera }
    /// The camera alone decides presence, so the presence texts name the camera.
    private var presenceIsCamera: Bool { presenceSource == .camera }
    /// The sensor alone decides presence, so the camera-only options are disabled.
    private var cameraOptionsOff: Bool { presenceSource == .sensor }
    /// The boolean sensors the presence sensor picker lists.
    private var booleanSensors: [SensorItem] { core.snapshot.settings?.sensors?.sensorsOfKind(.boolean) ?? [] }

    /// The presence source with, for a sensor source, the yes-or-no sensor and the absence wait. These stay usable while
    /// presence protection is off, since the source decides what the presence checks read.
    @ViewBuilder private var presenceSourceControls: some View {
        Picker(AppText.string("presenceSource.title", locale: locale), selection: presenceSourceSelection) {
            Text(AppText.string("presenceSource.camera", locale: locale)).tag(SensorPresenceSource.camera)
            Text(AppText.string("presenceSource.sensor", locale: locale)).tag(SensorPresenceSource.sensor)
            Text(AppText.string("presenceSource.both", locale: locale)).tag(SensorPresenceSource.cameraAndSensor)
        }
        Text(AppText.string("presenceSource.help", locale: locale))
            .font(.caption).foregroundStyle(.secondary)
        if presenceSource.usesSensor {
            if booleanSensors.isEmpty {
                Text(AppText.string("presenceSensor.noSensor", locale: locale))
                    .font(.caption).foregroundStyle(.secondary)
                Button(AppText.string("sensors.openPage", locale: locale)) { navigation.tab = .sensors }
            } else {
                Picker(AppText.string("presenceSensor.title", locale: locale), selection: presenceSensorSelection) {
                    Text(AppText.string("sensors.none", locale: locale)).tag(String?.none)
                    ForEach(booleanSensors, id: \.id) { sensor in
                        Text(sensor.name).tag(Optional(sensor.id))
                    }
                }
                Text(AppText.string("presenceSensor.help", locale: locale))
                    .font(.caption).foregroundStyle(.secondary)
            }
            StepperRow(title: AppText.string("presenceSensor.wait", locale: locale), value: absenceWaitSelection,
                       range: 0...600, unit: "s")
            Text(AppText.string("presenceSensor.waitHelp", locale: locale))
                .font(.caption).foregroundStyle(.secondary)
        }
    }

    /// The presence source. The setter writes it with the yes-or-no sensor it needs (SensorSettings.choosePresenceSource).
    private var presenceSourceSelection: Binding<SensorPresenceSource> {
        Binding(
            get: { presenceSource },
            set: { source in
                var sensors = core.snapshot.settings?.sensors ?? SensorSettings.defaults
                sensors.choosePresenceSource(source)
                core.updateSensors(sensors)
            }
        )
    }

    /// The yes-or-no sensor that reports presence; nil for none.
    private var presenceSensorSelection: Binding<String?> {
        Binding(
            get: { core.snapshot.settings?.sensors?.presenceSensorID },
            set: { id in
                var sensors = core.snapshot.settings?.sensors ?? SensorSettings.defaults
                sensors.presenceSensorID = id
                core.updateSensors(sensors)
            }
        )
    }

    /// The seconds the sensor must report absence before it counts: 0 to 600.
    private var absenceWaitSelection: Binding<Double> {
        Binding(
            get: { Double(core.snapshot.settings?.sensors?.absenceWaitSeconds ?? SensorSettings.defaults.absenceWaitSeconds) },
            set: { seconds in
                var sensors = core.snapshot.settings?.sensors ?? SensorSettings.defaults
                sensors.absenceWaitSeconds = min(600, max(0, Int(seconds.rounded())))
                core.updateSensors(sensors)
            }
        )
    }

    /// The check interval with its caption under the stepper. Its own property keeps the Protection tab within the type
    /// checker's limits.
    private var checkIntervalRow: some View {
        VStack(alignment: .leading, spacing: 4) {
            StepperRow(title: AppText.string("check", locale: locale), value: $presentInterval, range: 5...300, unit: "s")
            Text(AppText.string("checkHelp", locale: locale))
                .font(.caption).foregroundStyle(.secondary)
        }
    }

    /// The return interval with its caption under the field. The field shows the decimal separator of the app's language.
    private var returnIntervalRow: some View {
        VStack(alignment: .leading, spacing: 4) {
            DecimalStepperRow(title: AppText.string("return", locale: locale), value: $returnInterval,
                              range: 0.25...5, step: 0.25, decimals: 2, unit: "s", locale: locale)
            Text(AppText.string("returnHelp", locale: locale))
                .font(.caption).foregroundStyle(.secondary)
        }
    }

    /// Advanced tab: the camera (which one, its state, keeping it on between checks), then the CoreML compute-unit
    /// preference and the current inference route.
    private var advancedTab: some View {
        Form {
            Section(AppText.string("camera", locale: locale)) {
                Picker(AppText.string("camera", locale: locale), selection: cameraSelection) {
                    Text(AppText.string("cameraPicker", locale: locale)).tag(String?.none)
                    ForEach(cameras, id: \.uniqueID) { device in Text(device.localizedName).tag(Optional(device.uniqueID)) }
                }
                // The dot is cyan only while the camera reports a face (AppText.cameraReportsFace); the text is unchanged.
                StatusLabel(kind: AppText.cameraReportsFace(core.snapshot) ? .ok : .neutral,
                            text: AppText.cameraInlineStatus(core.snapshot, locale: locale))
                cameraPrivacyRow
                Toggle(AppText.string("alwaysOnCamera", locale: locale), isOn: $alwaysOnCamera)
                    .help(AppText.string("alwaysOnCameraHelp", locale: locale))
                Text(AppText.string("alwaysOnCameraWarning", locale: locale))
                    .font(.caption).foregroundStyle(.secondary)
                faceConfidenceRows
                Text(AppText.string("cameraHelp", locale: locale))
                    .font(.caption).foregroundStyle(.secondary)
            }
            InferenceSettingsView(selection: $inferenceDevice, report: inferenceReport, locale: locale)
        }
        .formStyle(.grouped)
    }

    /// Opens the Camera privacy pane while the camera reads "permission", the status the camera line above shows.
    @ViewBuilder private var cameraPrivacyRow: some View {
        if cameraNeedsPermission {
            Button(AppText.string("cameraPrivacyLink", locale: locale)) {
                if let url = URL(string: "x-apple.systempreferences:com.apple.preference.security?Privacy_Camera") {
                    NSWorkspace.shared.open(url)
                }
            }
        }
    }

    /// Whether the status the camera line shows is "permission": display_status first, as AppText.cameraInlineStatus reads it.
    private var cameraNeedsPermission: Bool {
        (core.snapshot.camera?.display_status ?? core.snapshot.camera?.status) == "permission"
    }

    /// The minimum face confidence: the slider with its value, its help, the default button and the last reading.
    /// Its own property keeps the Advanced camera section within the type checker's limits.
    @ViewBuilder private var faceConfidenceRows: some View {
        LabeledContent(AppText.string("faceConfidence.title", locale: locale)) {
            HStack {
                Slider(value: faceConfidenceSelection, in: FaceConfidence.range, step: FaceConfidence.stepPercent)
                    .accessibilityLabel(AppText.string("faceConfidence.title", locale: locale))
                    .accessibilityValue("\(Int(faceConfidenceValue))%")
                Text("\(Int(faceConfidenceValue))%").monospacedDigit()
            }
        }
        Text(AppText.string("faceConfidence.help", locale: locale))
            .font(.caption).foregroundStyle(.secondary)
        Button(AppText.string("faceConfidence.useDefault", locale: locale)) {
            setFaceConfidence(FaceConfidence.defaultPercent)
        }
        .disabled(faceConfidenceValue == FaceConfidence.defaultPercent)
        if let reading = FaceConfidence.readingPercent(core.snapshot.camera?.face_confidence) {
            Text(AppText.string("faceConfidence.reading", locale: locale)
                .replacingOccurrences(of: "{0}", with: String(reading)))
                .font(.caption).foregroundStyle(.secondary)
        } else {
            Text(AppText.string("faceConfidence.noReading", locale: locale))
                .font(.caption).foregroundStyle(.secondary)
        }
        Text(AppText.string("faceConfidence.readingHelp", locale: locale))
            .font(.caption).foregroundStyle(.secondary)
    }

    /// The minimum face confidence the slider shows: the draft, loaded from the stored setting and then owned by the user.
    private var faceConfidenceValue: Double {
        faceConfidence.percent
    }

    /// The slider's binding. SwiftUI calls the setter only for a user move, so a sync from the snapshot never writes.
    private var faceConfidenceSelection: Binding<Double> {
        Binding(get: { faceConfidence.percent },
                set: { setFaceConfidence($0) })
    }

    /// Keyboard tab: hardware keys, step sizes, and the permissions they need.
    private var keyboardTab: some View {
        Form {
            Section {
                Toggle(AppText.string("hardwareKeys.toggle", locale: locale), isOn: Binding(
                    get: { hardwareKeys },
                    set: { enabled in
                        hardwareKeys = enabled
                        if enabled && didLoad { requestHardwareKeyPermission() }
                    }
                ))
                    .help(AppText.string("hardwareKeys.help", locale: locale))
                // The dot follows hardwareKeyStatusKind: cyan only while keyboard routing is active; every other state is neutral.
                StatusLabel(kind: hardwareKeyStatusKind,
                            text: AppText.string(core.hardwareKeyStatusKey, locale: locale))
                    .font(.caption)
                StepperRow(title: AppText.string("hardwareKeys.brightnessStep", locale: locale),
                           value: $brightnessKeyStep, range: 1...15, unit: "pt")
                    .disabled(!hardwareKeys)
                StepperRow(title: AppText.string("hardwareKeys.volumeStep", locale: locale),
                           value: $volumeKeyStep, range: 1...15, unit: "pt")
                    .disabled(!hardwareKeys)
            } header: {
                Text(AppText.string("hardwareKeys.title", locale: locale))
            } footer: {
                Text(AppText.string("hardwareKeys.stepHelp", locale: locale))
            }
            // On-screen indicator for external monitors: after the keyboard controls, before the permissions.
            Section {
                VStack(alignment: .leading, spacing: 4) {
                    Toggle(isOn: $osdBrightness) {
                        Label(AppText.string("osd.brightness.toggle", locale: locale), systemImage: "sun.max")
                    }
                    .disabled(!hardwareKeys)
                    Text(AppText.string("osd.brightness.help", locale: locale))
                        .font(.caption).foregroundStyle(.secondary)
                }
                VStack(alignment: .leading, spacing: 4) {
                    Toggle(isOn: $osdVolume) {
                        Label(AppText.string("osd.volume.toggle", locale: locale), systemImage: "speaker.wave.2")
                    }
                    .disabled(!hardwareKeys)
                    Text(AppText.string("osd.volume.help", locale: locale))
                        .font(.caption).foregroundStyle(.secondary)
                }
            } header: {
                Text(AppText.string("osd.title", locale: locale))
            } footer: {
                Text(AppText.string("osd.footer", locale: locale))
            }
            if hardwareKeys {
                Section {
                    permissionRow(
                        title: AppText.string("hardwareKeys.accessibility", locale: locale),
                        granted: core.hardwareKeyPermissions.accessibility,
                        requestKey: "hardwareKeys.requestPermission",
                        request: { (NSApp.delegate as? MenuBarController)?.requestAccessibilityPermission() },
                        openURL: "x-apple.systempreferences:com.apple.preference.security?Privacy_Accessibility")
                    permissionRow(
                        title: AppText.string("hardwareKeys.inputMonitoring", locale: locale),
                        granted: core.hardwareKeyPermissions.inputMonitoring,
                        requestKey: "hardwareKeys.requestInputMonitoring",
                        request: { (NSApp.delegate as? MenuBarController)?.requestInputMonitoringPermission() },
                        openURL: "x-apple.systempreferences:com.apple.preference.security?Privacy_ListenEvent")
                } header: {
                    Text(AppText.string("settings.permissions.title", locale: locale))
                } footer: {
                    Text(AppText.string("hardwareKeys.permissionsHelp", locale: locale))
                }
            }
        }
        .formStyle(.grouped)
    }

    /// One permission row: a status line, then the request button, which appears only until the permission is
    /// granted, and the open-settings button, disabled once granted.
    private func permissionRow(title: String, granted: Bool, requestKey: String, request: @escaping () -> Void,
                               openURL: String) -> some View {
        HStack {
            StatusLabel(kind: granted ? .ok : .neutral,
                        text: title + ": " + AppText.string(granted ? "hardwareKeys.granted" : "hardwareKeys.notGranted", locale: locale))
            Spacer()
            if !granted {
                Button(AppText.string(requestKey, locale: locale), action: request)
            }
            Button(AppText.string("hardwareKeys.openSettings", locale: locale)) {
                if let url = URL(string: openURL) { NSWorkspace.shared.open(url) }
            }
            .disabled(granted)
        }
        .controlSize(.small)
    }

    private func load() {
        guard let value = core.snapshot.settings else { return }
        didLoad = true
        locale = value.locale; presence = value.presence_protection_enabled
        alwaysOnCamera = value.always_on_camera ?? false
        screensaver = value.screensaver_protection_enabled; battery = value.suspend_presence_on_battery
        keepAwakeWithPresence = value.keep_awake_with_presence ?? false
        lockOnAbsence = value.lock_on_absence ?? false
        // A snapshot from an older core may hold a delay outside the slider range, or none; AbsenceDraft clamps it before it is shown.
        lockDelay = AbsenceDraft.clampedDelay(value.lock_delay_s)
        // Only "screensaver" is shown as the screensaver; any other stored value, or none, shows as "lock" (AbsenceDraft).
        absenceAction = AbsenceDraft.normalizedAction(value.absence_action)
        login = value.launch_at_login; presentInterval = Double(value.presence_sampling_interval_s)
        hardwareKeys = value.hardware_keys_enabled ?? false
        osdBrightness = value.osd_brightness_enabled ?? true
        osdVolume = value.osd_volume_enabled ?? false
        brightnessKeyStep = Double(value.brightness_key_step ?? 5)
        volumeKeyStep = Double(value.volume_key_step ?? 5)
        presenceMinBrightness = storedPresenceMinBrightness(value)
        returnInterval = Double(value.return_sampling_interval_s)
        inferenceDevice = value.inference_device ?? "auto"
        faceConfidence.load(value.face_confidence_percent)
    }

    private func save() {
        guard didLoad else { return }
        var settings = core.snapshot.settings ?? CoreSettings()
        settings.locale = locale; settings.presence_protection_enabled = presence
        settings.always_on_camera = alwaysOnCamera
        settings.screensaver_protection_enabled = screensaver; settings.suspend_presence_on_battery = battery
        settings.keep_awake_with_presence = keepAwakeWithPresence
        settings.lock_on_absence = lockOnAbsence; settings.lock_delay_s = lockDelay
        settings.absence_action = absenceAction
        settings.launch_at_login = login; settings.presence_sampling_interval_s = presentInterval
        settings.return_sampling_interval_s = returnInterval
        settings.hardware_keys_enabled = hardwareKeys
        settings.brightness_key_step = Int(brightnessKeyStep.rounded())
        settings.volume_key_step = Int(volumeKeyStep.rounded())
        settings.osd_brightness_enabled = osdBrightness
        settings.osd_volume_enabled = osdVolume
        // The presence threshold is not saved here: the shown value may belong to the monitored display, so
        // writePresenceMinBrightness sends it. save() keeps the stored threshold from the latest snapshot.
        settings.inference_device = inferenceDevice
        // The last value sent, so a save made before the snapshot publishes does not undo it.
        settings.face_confidence_percent = faceConfidence.percent
        core.updateSettings(settings)
    }

    /// Writes one monitor's protection opt-out directly, with no draft: save() keeps this field from the latest snapshot.
    private func setMonitorProtection(_ monitorID: String, enabled: Bool) {
        guard var next = core.snapshot.settings else { return }
        var disabled = Set(next.protectionDisabled ?? [])
        if enabled { disabled.remove(monitorID) } else { disabled.insert(monitorID) }
        next.protectionDisabled = disabled.sorted()
        core.updateSettings(next)
    }

    /// Writes the minimum face confidence when the user changes the draft. The draft holds the last value sent, so a
    /// repeated value is not written again, and a snapshot that has not published yet cannot cause a stale write.
    private func setFaceConfidence(_ value: Double) {
        guard faceConfidence.choose(value), var next = core.snapshot.settings else { return }
        next.face_confidence_percent = value
        core.updateSettings(next)
    }

    /// The threshold the slider shows: the monitored display's own value, or the global one when no display resolves
    /// or the display has no entry yet.
    private func storedPresenceMinBrightness(_ settings: CoreSettings) -> Double {
        var value = settings.presence_min_brightness_percent ?? 20
        if let id = core.snapshot.monitoredDisplay.id, let byDisplay = settings.presenceMinBrightnessByDisplay?[id] {
            value = byDisplay
        }
        // A snapshot from an older core may hold a value outside the range; clamp it before showing it.
        return min(max(value, PresenceThreshold.minimumPercent), PresenceThreshold.maximumPercent)
    }

    /// Re-reads the shown threshold from the latest snapshot, so a change of monitored display shows that display's value.
    private func syncPresenceMinBrightness() {
        guard let settings = core.snapshot.settings else { return }
        presenceMinBrightness = storedPresenceMinBrightness(settings)
    }

    /// The name of the monitored display for the threshold caption, or nil when none resolves.
    private var monitoredDisplayName: String? {
        guard let id = core.snapshot.monitoredDisplay.id else { return nil }
        if id == BuiltInProtectionController.displayID { return AppText.string("builtin.name", locale: locale) }
        return connectedMonitors.first(where: { $0.id == id })?.name
    }

    /// The slider's binding. SwiftUI calls the setter only for a user move, so a sync from the snapshot never writes.
    private var presenceMinBrightnessSelection: Binding<Double> {
        Binding(get: { presenceMinBrightness }, set: { writePresenceMinBrightness($0) })
    }

    /// Writes the threshold of the monitored display, or the global value when none resolves. Direct, like the protection
    /// toggles, so save() never sends the threshold and a per-display value cannot land in the global field.
    private func writePresenceMinBrightness(_ requested: Double) {
        let value = min(max(requested, PresenceThreshold.minimumPercent), PresenceThreshold.maximumPercent)
        presenceMinBrightness = value
        guard var next = core.snapshot.settings else { return }
        if let id = core.snapshot.monitoredDisplay.id {
            var byDisplay = next.presenceMinBrightnessByDisplay ?? [:]
            byDisplay[id] = value
            next.presenceMinBrightnessByDisplay = byDisplay
        } else {
            next.presence_min_brightness_percent = value
        }
        core.updateSettings(next)
    }

    /// Writes the built-in automatic-brightness option directly, with no draft: save() keeps this field from the latest snapshot.
    private func setBuiltInAutoBrightnessOption(_ enabled: Bool) {
        guard var next = core.snapshot.settings else { return }
        next.builtinAutoBrightnessOffOnProtection = enabled
        core.updateSettings(next)
    }
}

/// A page's sidebar icon, drawn like the System Settings tiles: a white symbol on a rounded, colored square.
private struct SettingsSidebarTile: View {
    let tab: SettingsTab

    var body: some View {
        let rgb = tab.tileColor
        Image(systemName: tab.symbolName)
            .font(.system(size: 11, weight: .semibold))
            .foregroundStyle(.white)
            .frame(width: 20, height: 20)
            .background(
                Color(hex: rgb).gradient,
                in: RoundedRectangle(cornerRadius: 5, style: .continuous))
            .accessibilityHidden(true)
    }
}

private struct InferenceSettingsView: View {
    @Binding var selection: String
    @ObservedObject var report: InferenceDeviceSelection.Report
    let locale: String

    /// Only the section: the Advanced tab's Form supplies the grouping, formatting and padding.
    var body: some View {
        Section(AppText.string("inference.title", locale: locale)) {
            Picker(AppText.string("inference.title", locale: locale), selection: $selection) {
                ForEach(InferenceDeviceSelection.options) { option in
                    Text(AppText.string(option.labelKey, locale: locale)).tag(option.id)
                }
                if !InferenceDeviceSelection.options.contains(where: { $0.id == selection }) {
                    Text(AppText.inferenceUnavailableLabel(id: selection, locale: locale))
                        .tag(selection)
                }
            }
            Text(AppText.string("inference.help", locale: locale))
                .font(.caption).foregroundStyle(.secondary)
            Text(AppText.string("inference.discreteHelp", locale: locale))
                .font(.caption).foregroundStyle(.secondary)
            if report.decided {
                let active = AppText.inferenceActiveLabel(id: report.value.activeId,
                                                         fallback: report.value.activeLabel, locale: locale)
                // Warning while the notice below reports a fallback; otherwise positive.
                StatusLabel(kind: inferenceNoticeKey != nil ? .warning : .ok, text: AppText.string("inference.inUse", locale: locale)
                    .replacingOccurrences(of: "{0}", with: active))
            } else {
                StatusLabel(kind: .neutral, text: AppText.string("inference.notDecided", locale: locale))
            }
            if let noticeKey = inferenceNoticeKey {
                Label(AppText.string(noticeKey, locale: locale), systemImage: "exclamationmark.triangle")
                    .foregroundStyle(.orange)
            }
        }
    }

    private var inferenceNoticeKey: String? {
        switch report.value.state {
        case .unavailable: return "inference.notice.unavailable"
        case .failed: return "inference.notice.failed"
        case .ok, .autoCPU: return nil
        }
    }
}

enum LoginItemController {
    static func setEnabled(_ enabled: Bool) -> Error? {
        do {
            if enabled { try SMAppService.mainApp.register() }
            else { try SMAppService.mainApp.unregister() }
            return nil
        } catch {
            NSLog("TelaViva: launch-at-login update failed: %@", error.localizedDescription)
            return error
        }
    }
}
