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
                return SensorSettings.editText(number, language: AppText.resolvedLanguage(locale))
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

    /// The text without the ASCII spaces at either end, which is how the Windows page trims its address.
    static func trimmedSpaces(_ text: String) -> String {
        text.trimmingCharacters(in: CharacterSet(charactersIn: " "))
    }
}

/// The Sensors page of Settings: the Home Assistant server and its connection test, then the sensors the app reads. It
/// follows the Windows SensorsPage: the same sections, the same checks on each field, and the same texts.
struct SensorsView: View {
    /// The address shown as the example in the empty address field.
    private static let addressExample = "http://homeassistant.local:8123"

    @ObservedObject var core: CoreBridge
    @ObservedObject var service: SensorService
    /// The fields and switches are drafts: the snapshot fills them once, and the user owns them until a commit.
    @State private var address = ""
    /// The token typed in the box. It is never filled from storage, and it is cleared once it is saved.
    @State private var tokenDraft = ""
    @State private var enabledDraft = false
    /// Why the last commit was refused, as text. Nil when there is no notice.
    @State private var notice: String?
    @State private var loaded = false
    @State private var showsAddSheet = false
    @State private var renameTarget: RenameTarget?
    @State private var pendingRemoval: PendingRemoval?
    @StateObject private var connectionTest = SensorConnectionTest()
    @FocusState private var focus: Field?

    private enum Field: Hashable {
        case address, token
    }

    /// The sensor settings the page shows: the latest snapshot's, or the defaults before the first one.
    private var sensorSettings: SensorSettings { core.snapshot.settings?.sensors ?? .defaults }
    private var server: SensorServer { sensorSettings.server }
    private var locale: String? { core.snapshot.settings?.locale }
    /// The token state of the stored server, or nil when the service has not answered for its address yet.
    private var shownTokenState: SensorTokenState? {
        guard let status = service.tokenStatus, status.key == server.url else { return nil }
        return status.state
    }
    private var connectionState: String { core.snapshot.sensors?.connection ?? "disabled" }
    private var connectionError: String? { core.snapshot.sensors?.error }
    /// Whether the address draft asks for plain http, which sends the token without encryption.
    private var addressIsInsecure: Bool {
        SensorDisplay.trimmedSpaces(address).lowercased().hasPrefix("http://")
    }

    var body: some View {
        Form {
            serverSection
            sensorsSection
        }
        .formStyle(.grouped)
        .onAppear {
            loadDrafts()
            service.refreshTokenStatus(url: server.url)
        }
        .onChange(of: core.snapshot.revision) { _, _ in
            if loaded { syncSwitches() } else { loadDrafts() }
        }
        .onChange(of: server.url) { _, _ in
            service.refreshTokenStatus(url: server.url)
        }
        .onChange(of: focus) { old, new in
            // Leaving the token box saves it; leaving the address field commits the server.
            if old == .token && new != .token { commitToken() }
            if old == .address && new != .address { commitServer() }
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
            connectionRows
        } header: {
            Text(AppText.string("sensors.server.title", locale: locale))
        }
    }

    /// The address and the token. The stored token is never shown: the box stays empty, and its placeholder says that one
    /// is saved.
    private var serverFields: some View {
        Group {
            LabeledContent(AppText.string("sensors.address.label", locale: locale)) {
                TextField(Self.addressExample, text: $address)
                    .frame(width: 260)
                    .focused($focus, equals: .address)
                    .onSubmit { commitServer() }
                    .accessibilityLabel(AppText.string("sensors.address.label", locale: locale))
            }
            if addressIsInsecure {
                Label(AppText.string("sensors.address.insecure", locale: locale), systemImage: "exclamationmark.triangle")
                    .foregroundStyle(.orange)
            }
            LabeledContent(AppText.string("sensors.token.label", locale: locale)) {
                SecureField(tokenPlaceholder, text: $tokenDraft)
                    .frame(width: 260)
                    .focused($focus, equals: .token)
                    .onSubmit { commitToken() }
                    .accessibilityLabel(AppText.string("sensors.token.label", locale: locale))
            }
            Text(AppText.string("sensors.token.help", locale: locale))
                .font(.caption)
                .foregroundStyle(.secondary)
            if shownTokenState == .unreadable {
                Label(AppText.string("sensors.token.unreadable", locale: locale), systemImage: "exclamationmark.triangle")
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
            // A loading state has no status dot: a spinner stands in for it, as on the About page.
            HStack(spacing: 8) {
                ProgressView()
                    .controlSize(.small)
                Text(AppText.string("sensors.test.testing", locale: locale))
            }
            .accessibilityElement(children: .combine)
        case .succeeded:
            StatusLabel(kind: .ok, text: AppText.string("sensors.test.success", locale: locale))
        case .failed(let key):
            StatusLabel(kind: .error, text: AppText.string(key, locale: locale))
        }
    }

    private var tokenPlaceholder: String {
        shownTokenState == .saved ? AppText.string("sensors.token.saved", locale: locale) : ""
    }

    /// Green while connected, a warning while enabled with an error, neutral otherwise.
    private var stateKind: StatusKind {
        if server.enabled && connectionState == "connected" { return .ok }
        if server.enabled && connectionError != nil { return .warning }
        return .neutral
    }

    /// The Test button is enabled only for a stored server that is on and has an address, as on Windows.
    private var canTest: Bool {
        server.enabled && !server.url.isEmpty && !connectionTest.isRunning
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
        address = stored.server.url
        enabledDraft = stored.server.enabled
    }

    /// Copies the switch from the stored settings on each snapshot, so a refused change goes back to what is stored.
    private func syncSwitches() {
        enabledDraft = server.enabled
    }

    // MARK: Commits

    /// Reads and checks the server drafts. An address that the core refuses stays in its field, with its reason shown.
    /// A valid address is shown in the form the core stores it. Nothing is saved here; the caller decides. Nil when the
    /// draft cannot be used.
    private func readServerDraft() -> SensorServer? {
        var next = server
        next.enabled = enabledDraft
        let typed = SensorDisplay.trimmedSpaces(address)
        if typed.isEmpty {
            if enabledDraft {
                notice = AppText.string("sensors.needAddress", locale: locale)
                enabledDraft = false
                return nil
            }
            next.url = ""
        } else {
            guard let normalized = service.normalizedAddress(typed) else {
                notice = AppText.string("sensors.address.invalid", locale: locale)
                return nil
            }
            next.url = normalized
            address = normalized
        }
        guard next.isValid else {
            notice = AppText.string("sensors.address.invalid", locale: locale)
            return nil
        }
        notice = nil
        return next
    }

    /// Submits the server draft in one settings update, when it differs from the stored server.
    private func commitServer() {
        guard loaded, let next = readServerDraft(), next != server else { return }
        applyServer(next)
    }

    /// Stores a new server. The token of the old address goes with it when the address changes or the server is removed.
    /// A running connection test stops and its result goes, so a result for the old server is never shown under the new one.
    private func applyServer(_ next: SensorServer) {
        connectionTest.clear()
        service.forgetTokens(oldServer: server, newServer: next)
        var sensors = sensorSettings
        sensors.server = next
        core.updateSensors(sensors)
    }

    /// Saves the typed token for the server address. A changed address is stored first, so the token goes with the
    /// address it was typed for. The box is cleared only once the token is saved: a refused address or a refused save
    /// keeps the typed token.
    private func commitToken() {
        guard loaded, !tokenDraft.isEmpty, let next = readServerDraft() else { return }
        guard !next.url.isEmpty else {
            notice = AppText.string("sensors.needAddress", locale: locale)
            return
        }
        let token = tokenDraft
        if next != server {
            applyServer(next)
        }
        if service.saveToken(url: next.url, token: token) {
            tokenDraft = ""
            notice = nil
        } else {
            notice = AppText.string("sensors.token.saveFailed", locale: locale)
        }
    }

    /// Disables the server, clears its address, and deletes the token stored for it.
    private func removeServer() {
        guard loaded else { return }
        connectionTest.clear()
        service.forgetTokens(oldServer: server, newServer: nil)
        var sensors = sensorSettings
        sensors.server = .defaults
        core.updateSensors(sensors)
        enabledDraft = false
        address = ""
        tokenDraft = ""
        notice = nil
    }

    private func startTest() {
        guard !connectionTest.isRunning else { return }
        commitToken()
        guard let next = readServerDraft(), next.enabled, !next.url.isEmpty else { return }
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
                    .monospacedDigit()
                Text(SensorDisplay.receivedText(receivedAtMs: value?.receivedAtMs, nowMs: nowMs, locale: locale))
                    .font(.caption)
                    .monospacedDigit()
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

    /// Ends any test and clears its result line, for a server change: a result for the old server is never shown.
    func clear() {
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
            guard let self, self.isRunning, let list else { return }
            if list.state == "connected" {
                self.finish(.succeeded)
            } else if let key = SensorDisplay.errorKey(list.error) {
                self.finish(.failed(key))
            } else if list.state == "failed" {
                self.finish(.failed("sensors.error.unreachable"))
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
