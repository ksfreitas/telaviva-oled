import SwiftUI
import Combine

/// Texts and mappings that the Sensors page and the Add sensor sheet share: the macOS counterpart of the Windows
/// SensorPageSupport.cpp. Every text is looked up with AppText, so the strings stay in Localization.swift.
enum SensorDisplay {
    /// The localization key of the plain sentence for a connection error code from the core, or nil for an empty or
    /// unknown code. On macOS local_network_denied has its own sentence; Windows shows the unreachable one.
    static func errorKey(_ code: String?) -> String? {
        guard let code else { return nil }
        switch code {
        case "unreachable": return "sensors.error.unreachable"
        case "local_network_denied": return "sensors.error.localNetworkDenied"
        case "host_not_found": return "sensors.error.hostNotFound"
        case "tls_untrusted": return "sensors.error.tlsUntrusted"
        case "tls_failed": return "sensors.error.tlsFailed"
        case "auth": return "sensors.error.auth"
        case "rejected": return "sensors.error.rejected"
        case "subscribe_denied": return "sensors.error.subscribeDenied"
        case "protocol": return "sensors.error.protocol"
        case "closed": return "sensors.error.closed"
        default: return nil
        }
    }

    /// The localization key of the connection state: off when the server is disabled, otherwise connecting, connected
    /// or not connected. The core's connection values are "disabled", "connecting", "connected" and "disconnected".
    static func stateKey(enabled: Bool, connection: String) -> String {
        guard enabled, connection != "disabled" else { return "sensors.state.off" }
        switch connection {
        case "connecting": return "sensors.state.connecting"
        case "connected": return "sensors.state.connected"
        default: return "sensors.state.disconnected"
        }
    }

    /// The status kind of a sensor's value: ok while it reads, a warning when offline, an error when unreadable, and
    /// neutral while it waits for a message.
    static func valueKind(_ status: String) -> StatusKind {
        switch status {
        case "ok": return .ok
        case "offline": return .warning
        case "invalid": return .error
        default: return .neutral
        }
    }

    /// The text of a sensor's value: its number, Present or Absent for a boolean one, or the text of its status.
    static func valueText(_ value: SensorValue?, kind: SensorKind, locale: String?) -> String {
        switch value?.status ?? "waiting" {
        case "ok":
            switch (kind, value?.value) {
            case (.numeric, .number(let number)?):
                return formatNumber(number)
            case (.boolean, .bool(let flag)?):
                return AppText.string(flag ? "sensors.value.present" : "sensors.value.absent", locale: locale)
            default:
                return AppText.string("sensors.value.waiting", locale: locale)
            }
        case "offline":
            return AppText.string("sensors.value.offline", locale: locale)
        case "invalid":
            return AppText.string("sensors.value.invalid", locale: locale)
        default:
            return AppText.string("sensors.value.waiting", locale: locale)
        }
    }

    /// A number without a fraction when it is whole, otherwise up to three decimals with trailing zeros removed.
    static func formatNumber(_ value: Double) -> String {
        guard value.isFinite else { return "" }
        var text = String(format: "%.3f", value)
        if text.contains(".") {
            while text.hasSuffix("0") { text.removeLast() }
            if text.hasSuffix(".") { text.removeLast() }
        }
        return text == "-0" ? "0" : text
    }

    /// "Received N s ago" or "Received N min ago" for the last message, measured against `nowMs`, or "Not received yet".
    static func receivedText(receivedAtMs: Int?, nowMs: Int, locale: String?) -> String {
        guard let receivedAtMs else { return AppText.string("sensors.received.none", locale: locale) }
        let elapsed = nowMs > receivedAtMs ? nowMs - receivedAtMs : 0
        if elapsed < 60_000 {
            return AppText.string("sensors.received.seconds", locale: locale)
                .replacingOccurrences(of: "{0}", with: String(elapsed / 1_000))
        }
        return AppText.string("sensors.received.minutes", locale: locale)
            .replacingOccurrences(of: "{0}", with: String(elapsed / 60_000))
    }

    /// The default name of a sensor: the last segment of its field, or of its topic when it reads the whole message.
    static func defaultName(topic: String, field: String) -> String {
        let source = field.isEmpty ? topic : field
        let last = source.components(separatedBy: "/").last ?? ""
        return last.isEmpty ? topic : last
    }

    /// The port from its text: 1 to 5 ASCII digits that form a port from 1 to 65535, or nil.
    static func parsePort(_ text: String) -> Int? {
        let bytes = text.utf8
        guard (1...5).contains(bytes.count), bytes.allSatisfy({ (48...57).contains($0) }),
              let value = Int(text), SensorServer.isValidPort(value) else { return nil }
        return value
    }

    /// The text without the ASCII spaces at either end, which is how the Windows page trims its address and port.
    static func trimmedSpaces(_ text: String) -> String {
        text.trimmingCharacters(in: CharacterSet(charactersIn: " "))
    }
}

/// The Sensors page of Settings: the MQTT server and its connection test, then the sensors the app reads. It follows
/// the Windows SensorsPage: the same sections, the same checks on each field, and the same texts.
struct SensorsView: View {
    @ObservedObject var core: CoreBridge
    @ObservedObject var service: SensorService
    /// The fields and switches are drafts: the snapshot fills them once, and the user owns them until a commit.
    @State private var address = ""
    @State private var port = ""
    @State private var user = ""
    @State private var passwordDraft = ""
    @State private var enabledDraft = false
    @State private var tlsDraft = false
    /// Why the last commit was refused, as text. Nil when there is no notice.
    @State private var notice: String?
    @State private var loaded = false
    @State private var showsAddSheet = false
    @State private var renameTarget: RenameTarget?
    @State private var pendingRemoval: PendingRemoval?
    @StateObject private var connectionTest = SensorConnectionTest()
    @FocusState private var focus: Field?

    private enum Field: Hashable {
        case address, port, user, password
    }

    /// The sensor settings the page shows: the latest snapshot's, or the defaults before the first one.
    private var sensorSettings: SensorSettings { core.snapshot.settings?.sensors ?? .defaults }
    private var server: SensorServer { sensorSettings.server }
    private var locale: String? { core.snapshot.settings?.locale }
    /// The Keychain account of the stored server: its password state is looked up by this key.
    private var passwordKey: String { SensorPasswordStore.account(host: server.host, port: server.port) }
    /// The password state of the stored server, or nil when the service has not answered for it yet.
    private var shownPasswordState: SensorPasswordState? {
        guard let status = service.passwordStatus, status.key == passwordKey else { return nil }
        return status.state
    }
    private var connectionState: String { core.snapshot.sensors?.connection ?? "disabled" }
    private var connectionError: String? { core.snapshot.sensors?.error }
    private var hostIsValid: Bool { !server.host.isEmpty && SensorServer.isValidHost(server.host) }

    var body: some View {
        Form {
            serverSection
            sensorsSection
        }
        .formStyle(.grouped)
        .onAppear {
            loadDrafts()
            service.refreshPasswordStatus(host: server.host, port: server.port)
        }
        .onChange(of: core.snapshot.revision) { _, _ in
            if loaded { syncSwitches() } else { loadDrafts() }
        }
        .onChange(of: passwordKey) { _, _ in
            service.refreshPasswordStatus(host: server.host, port: server.port)
        }
        .onChange(of: focus) { old, new in
            // Leaving the password box saves it; leaving an address, port or user field commits the server fields.
            if old == .password && new != .password { commitPassword() }
            if let old, old != .password, new != old { commitServer() }
        }
        .onDisappear { connectionTest.stop() }
        .sheet(isPresented: $showsAddSheet) {
            AddSensorView(core: core, service: service)
        }
        .sheet(item: $renameTarget) { target in
            RenameSensorSheet(core: core, id: target.id, initialName: target.name, locale: locale)
        }
        .alert(pendingRemoval?.title ?? "", isPresented: removalPresented) {
            Button(AppText.string("sensors.remove.button", locale: locale), role: .destructive) {
                if let id = pendingRemoval?.id { removeSensor(id) }
            }
            Button(AppText.string("sensors.cancel", locale: locale), role: .cancel) { }
        } message: {
            Text(pendingRemoval?.message ?? "")
        }
    }

    // MARK: Server

    private var serverSection: some View {
        Section {
            Toggle(AppText.string("sensors.server.toggle", locale: locale), isOn: Binding(
                get: { enabledDraft },
                set: { enabledDraft = $0; commitServer() }
            ))
            if let notice {
                Label(notice, systemImage: "exclamationmark.triangle")
                    .foregroundStyle(.orange)
            }
            serverFields
            Toggle(AppText.string("sensors.tls.toggle", locale: locale), isOn: Binding(
                get: { tlsDraft },
                set: { tlsDraft = $0; commitServer() }
            ))
            if !tlsDraft {
                Label(AppText.string("sensors.tls.notice", locale: locale), systemImage: "exclamationmark.triangle")
                    .foregroundStyle(.orange)
            }
            connectionRows
        } header: {
            Text(AppText.string("sensors.server.title", locale: locale))
        }
    }

    /// Address, port, user name and password. The stored password is never shown: the box stays empty, and its
    /// placeholder says that one is saved.
    private var serverFields: some View {
        Group {
            LabeledContent(AppText.string("sensors.address", locale: locale)) {
                TextField("", text: $address)
                    .frame(width: 260)
                    .focused($focus, equals: .address)
                    .onSubmit { commitServer() }
                    .accessibilityLabel(AppText.string("sensors.address", locale: locale))
            }
            LabeledContent(AppText.string("sensors.port", locale: locale)) {
                TextField("", text: $port)
                    .frame(width: 120)
                    .focused($focus, equals: .port)
                    .onSubmit { commitServer() }
                    .accessibilityLabel(AppText.string("sensors.port", locale: locale))
            }
            LabeledContent(AppText.string("sensors.user", locale: locale)) {
                TextField("", text: $user)
                    .frame(width: 260)
                    .focused($focus, equals: .user)
                    .onSubmit { commitServer() }
                    .accessibilityLabel(AppText.string("sensors.user", locale: locale))
            }
            LabeledContent(AppText.string("sensors.password.label", locale: locale)) {
                SecureField(passwordPlaceholder, text: $passwordDraft)
                    .frame(width: 260)
                    .focused($focus, equals: .password)
                    .onSubmit { commitPassword() }
                    .accessibilityLabel(AppText.string("sensors.password.label", locale: locale))
            }
            if shownPasswordState == .unreadable {
                Label(AppText.string("sensors.password.unreadable", locale: locale), systemImage: "exclamationmark.triangle")
                    .foregroundStyle(.orange)
            }
        }
    }

    /// The Test button with its result, the connection state, the error from the core, and Remove server.
    private var connectionRows: some View {
        Group {
            HStack {
                Button(AppText.string("sensors.test.button", locale: locale)) { startTest() }
                    .disabled(!canTest)
                testStatus
            }
            StatusLabel(kind: stateKind, text: AppText.string(SensorDisplay.stateKey(enabled: server.enabled, connection: connectionState), locale: locale))
                .font(.caption)
            if server.enabled, let key = SensorDisplay.errorKey(connectionError) {
                StatusLabel(kind: .warning, text: AppText.string(key, locale: locale))
                    .font(.caption)
            }
            Button(AppText.string("sensors.server.remove", locale: locale)) { removeServer() }
        }
    }

    /// The line under the Test button: testing, the success, or the reason it failed.
    @ViewBuilder private var testStatus: some View {
        switch connectionTest.phase {
        case .idle:
            EmptyView()
        case .testing:
            StatusLabel(kind: .neutral, text: AppText.string("sensors.test.testing", locale: locale))
        case .succeeded:
            StatusLabel(kind: .ok, text: AppText.string("sensors.test.success", locale: locale))
        case .failed(let key):
            StatusLabel(kind: .error, text: AppText.string(key, locale: locale))
        }
    }

    private var passwordPlaceholder: String {
        shownPasswordState == .saved ? AppText.string("sensors.password.saved", locale: locale) : ""
    }

    /// Green while connected, a warning while enabled with an error, neutral otherwise.
    private var stateKind: StatusKind {
        if server.enabled && connectionState == "connected" { return .ok }
        if server.enabled && connectionError != nil { return .warning }
        return .neutral
    }

    /// The Test button is enabled only for a stored server that is on and has a valid address, as on Windows.
    private var canTest: Bool {
        server.enabled && hostIsValid && !connectionTest.isRunning
    }

    // MARK: Sensors

    private var sensorsSection: some View {
        Section {
            // The timeline re-reads the values and their age every second, without a snapshot.
            TimelineView(.periodic(from: .now, by: 1)) { _ in
                sensorRows
            }
            // The Add sensor sheet and the connection test share one browse session, so Add waits while a test runs.
            Button(AppText.string("sensors.add.open", locale: locale)) { openAddSheet() }
                .disabled(!server.enabled || connectionTest.isRunning)
        } header: {
            Text(AppText.string("sensors.list.title", locale: locale))
        }
    }

    /// One row per sensor, or the empty caption when there are none.
    @ViewBuilder private var sensorRows: some View {
        let nowMs = service.nowMs()
        if sensorSettings.items.isEmpty {
            Text(AppText.string("sensors.empty", locale: locale))
                .foregroundStyle(.secondary)
        }
        ForEach(sensorSettings.items, id: \.id) { item in
            SensorRowView(item: item, value: sensorValue(item.id), nowMs: nowMs, locale: locale,
                          rename: { renameTarget = RenameTarget(id: item.id, name: item.name) },
                          remove: { requestRemoval(item) })
        }
    }

    private func sensorValue(_ id: String) -> SensorValue? {
        core.snapshot.sensors?.values.first { $0.id == id }
    }

    /// The removal alert's binding: shown while a removal is waiting for confirmation.
    private var removalPresented: Binding<Bool> {
        Binding(get: { pendingRemoval != nil }, set: { if !$0 { pendingRemoval = nil } })
    }

    // MARK: Drafts

    /// Fills the drafts from the stored settings. Called when the page appears and when the first snapshot arrives.
    private func loadDrafts() {
        guard let settings = core.snapshot.settings else { return }
        let stored = settings.sensors ?? .defaults
        loaded = true
        address = stored.server.host
        port = String(stored.server.port)
        user = stored.server.username
        enabledDraft = stored.server.enabled
        tlsDraft = stored.server.tls
    }

    /// Copies the switches from the stored settings on each snapshot, so a refused change goes back to what is stored.
    private func syncSwitches() {
        enabledDraft = server.enabled
        tlsDraft = server.tls
    }

    // MARK: Commits

    /// Reads and checks the server drafts. A draft that is not valid is put back and its reason is shown. Nothing is
    /// saved here; the caller decides.
    private func readServerDraft() -> SensorServer? {
        let stored = server
        var next = stored
        next.enabled = enabledDraft
        next.tls = tlsDraft
        next.host = SensorDisplay.trimmedSpaces(address)
        next.username = user
        guard let parsedPort = SensorDisplay.parsePort(SensorDisplay.trimmedSpaces(port)) else {
            notice = AppText.string("sensors.invalid.port", locale: locale)
            port = String(stored.port)
            return nil
        }
        next.port = parsedPort
        if next.host.isEmpty {
            if next.enabled {
                notice = AppText.string("sensors.needAddress", locale: locale)
                address = stored.host
                enabledDraft = false
                return nil
            }
        } else if !SensorServer.isValidHost(next.host) {
            notice = AppText.string("sensors.invalid.address", locale: locale)
            address = stored.host
            return nil
        }
        guard SensorServer.isValidUsername(next.username) else {
            user = stored.username
            return nil
        }
        notice = nil
        return next
    }

    /// Submits the server drafts in one settings update. A changed address or port takes the password of the old one.
    private func commitServer() {
        guard loaded, let next = readServerDraft() else { return }
        let old = server
        guard next != old else { return }
        service.forgetPasswords(oldServer: old, newServer: next)
        var sensors = sensorSettings
        sensors.server = next
        core.updateSensors(sensors)
    }

    /// Saves the typed password for the address and port in the fields. The box is cleared at once, saved or not.
    private func commitPassword() {
        guard loaded, !passwordDraft.isEmpty else { return }
        let password = passwordDraft
        passwordDraft = ""
        let host = SensorDisplay.trimmedSpaces(address)
        guard !host.isEmpty else {
            notice = AppText.string("sensors.needAddress", locale: locale)
            return
        }
        guard SensorServer.isValidHost(host) else {
            notice = AppText.string("sensors.invalid.address", locale: locale)
            return
        }
        guard let parsedPort = SensorDisplay.parsePort(SensorDisplay.trimmedSpaces(port)) else {
            notice = AppText.string("sensors.invalid.port", locale: locale)
            return
        }
        if service.savePassword(host: host, port: parsedPort, password: password) {
            notice = nil
        } else {
            notice = AppText.string("sensors.password.saveFailed", locale: locale)
        }
    }

    /// Disables the server, clears its address and user name, and deletes the password stored for it.
    private func removeServer() {
        guard loaded else { return }
        let old = server
        connectionTest.stop()
        service.forgetPasswords(oldServer: old, newServer: nil)
        var sensors = sensorSettings
        sensors.server.enabled = false
        sensors.server.host = ""
        sensors.server.username = ""
        core.updateSensors(sensors)
        enabledDraft = false
        address = ""
        user = ""
        passwordDraft = ""
        notice = nil
    }

    private func startTest() {
        guard !connectionTest.isRunning else { return }
        commitPassword()
        guard let next = readServerDraft(), next.enabled, !next.host.isEmpty else { return }
        connectionTest.start(server: next, service: service)
    }

    private func openAddSheet() {
        connectionTest.stop()
        showsAddSheet = true
    }

    // MARK: Sensor changes

    /// A sensor that nothing uses is removed at once. One that automatic brightness or presence uses is confirmed first,
    /// and the alert names what stops.
    private func requestRemoval(_ item: SensorItem) {
        let usage = sensorSettings.usage(of: item.id)
        if usage.monitorIDs.isEmpty && !usage.presence {
            removeSensor(item.id)
            return
        }
        var lines: [String] = []
        if !usage.monitorIDs.isEmpty {
            let names = usage.monitorIDs.map { monitorName($0) }.joined(separator: ", ")
            lines.append(AppText.string("sensors.remove.confirm.brightness", locale: locale)
                .replacingOccurrences(of: "{0}", with: names))
        }
        if usage.presence {
            lines.append(AppText.string("sensors.remove.confirm.presence", locale: locale))
        }
        let title = AppText.string("sensors.remove.confirm.title", locale: locale)
            .replacingOccurrences(of: "{0}", with: item.name)
        pendingRemoval = PendingRemoval(id: item.id, title: title, message: lines.joined(separator: "\n"))
    }

    /// The name of a monitor in the removal alert: its name, or its id when it has no name.
    private func monitorName(_ id: String) -> String {
        let name = core.snapshot.monitors?.first(where: { $0.id == id })?.name ?? ""
        return name.isEmpty ? id : name
    }

    private func removeSensor(_ id: String) {
        var sensors = sensorSettings
        sensors.removeSensor(id: id)
        core.updateSensors(sensors)
    }
}

/// The sheet's target: the sensor being renamed, shown while it is set.
private struct RenameTarget: Identifiable {
    let id: String
    let name: String
}

/// A removal that waits for confirmation. The title and message are fixed when it is requested.
private struct PendingRemoval {
    let id: String
    let title: String
    let message: String
}

/// One sensor in the list: its name, kind, value and the age of its last message, with Rename and Remove.
private struct SensorRowView: View {
    let item: SensorItem
    let value: SensorValue?
    let nowMs: Int
    let locale: String?
    let rename: () -> Void
    let remove: () -> Void

    var body: some View {
        HStack(alignment: .top) {
            VStack(alignment: .leading, spacing: 4) {
                Text(item.name)
                Text(AppText.string(item.kind == .boolean ? "sensors.kind.boolean" : "sensors.kind.number", locale: locale))
                    .font(.caption)
                    .foregroundStyle(.secondary)
                StatusLabel(kind: SensorDisplay.valueKind(value?.status ?? "waiting"),
                            text: SensorDisplay.valueText(value, kind: item.kind, locale: locale))
                    .font(.caption)
                Text(SensorDisplay.receivedText(receivedAtMs: value?.receivedAtMs, nowMs: nowMs, locale: locale))
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
            Spacer()
            HStack(spacing: 8) {
                Button(AppText.string("sensors.renameButton", locale: locale), action: rename)
                Button(AppText.string("sensors.remove.button", locale: locale), action: remove)
            }
        }
    }
}

/// The rename sheet: one name field, with Cancel and Rename. Rename is enabled only for a name the core accepts.
private struct RenameSensorSheet: View {
    let core: CoreBridge
    let id: String
    let locale: String?
    @Environment(\.dismiss) private var dismiss
    @State private var name: String

    init(core: CoreBridge, id: String, initialName: String, locale: String?) {
        self.core = core
        self.id = id
        self.locale = locale
        _name = State(initialValue: initialName)
    }

    var body: some View {
        VStack(alignment: .leading, spacing: 12) {
            Text(AppText.string("sensors.rename", locale: locale))
                .font(.headline)
            TextField(AppText.string("sensors.add.name", locale: locale), text: $name)
                .frame(width: 320)
            HStack {
                Spacer()
                Button(AppText.string("sensors.cancel", locale: locale)) { dismiss() }
                    .keyboardShortcut(.cancelAction)
                Button(AppText.string("sensors.rename", locale: locale)) { rename() }
                    .keyboardShortcut(.defaultAction)
                    .disabled(!SensorSettings.isValidName(name))
            }
        }
        .padding(20)
    }

    private func rename() {
        var sensors = core.snapshot.settings?.sensors ?? .defaults
        guard sensors.renameSensor(id: id, to: name) else { return }
        core.updateSensors(sensors)
        dismiss()
    }
}

/// The connection test: a browse session read every half second for up to 15 seconds, until it connects or reports
/// an error. The phase drives the line under the Test button.
final class SensorConnectionTest: ObservableObject {
    enum Phase: Equatable {
        case idle
        case testing
        case succeeded
        /// The localization key of the sentence that explains the failure.
        case failed(String)
    }

    @Published private(set) var phase: Phase = .idle

    /// Reads per test: 30 reads half a second apart give up after about 15 seconds.
    private static let maximumReads = 30
    private var timer: Timer?
    private var reads = 0
    private var service: SensorService?

    var isRunning: Bool { phase == .testing }

    /// Opens the browse session for the server and starts reading it.
    func start(server: SensorServer, service: SensorService) {
        endSession()
        reads = 0
        phase = .testing
        self.service = service
        service.startBrowse(server: server)
        timer = Timer.scheduledTimer(withTimeInterval: 0.5, repeats: true) { [weak self] _ in
            self?.read()
        }
        read()
    }

    /// Ends a test in progress and closes its browse session. A finished test keeps its result on screen.
    func stop() {
        guard isRunning else { return }
        endSession()
        phase = .idle
    }

    private func read() {
        guard isRunning, let service else { return }
        reads += 1
        if reads > Self.maximumReads {
            finish(.failed("sensors.error.unreachable"))
            return
        }
        service.browseList { [weak self] list in
            guard let self, self.isRunning else { return }
            if list?.state == "connected" {
                self.finish(.succeeded)
            } else if let key = SensorDisplay.errorKey(list?.error) {
                self.finish(.failed(key))
            }
        }
    }

    private func finish(_ result: Phase) {
        endSession()
        phase = result
    }

    /// Stops the timer and closes the browse session, once.
    private func endSession() {
        timer?.invalidate()
        timer = nil
        service?.browseStop()
        service = nil
    }
}
