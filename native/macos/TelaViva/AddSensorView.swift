import SwiftUI
import Combine

/// The Add sensor sheet: the macOS counterpart of the Windows AddSensorDialog. It lists the entities the Home Assistant
/// server reports, or takes a typed entity ID, then names the sensor and saves it. However the sheet closes, the browse
/// session ends.
struct AddSensorView: View {
    /// The entity ID shown as the example in the typed field.
    private static let entityExample = "sensor.office_illuminance"

    @ObservedObject var core: CoreBridge
    let service: SensorService
    @Environment(\.dismiss) private var dismiss
    /// The entity list, read once a second until the browse answers, while the sheet is open.
    @StateObject private var listing = SensorEntityList()
    @State private var search = ""
    /// Whether the list shows every entity or only the relevant ones, which is the default.
    @State private var showAll = false
    /// The row picked in the list, by its entity ID.
    @State private var selectedEntityID: String?
    /// The entity the sensor reads: the picked row, or the typed entity ID. Nil while no valid entity is chosen.
    @State private var chosenEntityID: String?
    @State private var manualOpen = false
    @State private var entityText = ""
    /// The kind the chosen entity's domain gives the sensor.
    @State private var kind: SensorKind = .numeric
    @State private var name = ""
    /// The name last written as a suggestion, so a suggestion replaces the name only while the user has not changed it.
    @State private var suggestedName = ""

    private var locale: String? { core.snapshot.settings?.locale }
    private var sensorCount: Int { core.snapshot.settings?.sensors?.items.count ?? 0 }
    private var entities: [SensorBrowseEntity] { listing.result?.entities ?? [] }

    /// The entities that the list shows: the relevant ones unless "Show all" is on, narrowed by the search text.
    private var visibleEntities: [SensorBrowseEntity] {
        SensorEntityFilter.visible(entities, showAll: showAll, search: search)
    }

    /// Why the list is empty or incomplete, as the Windows listing line says it. Nil when the list is up to date.
    private var listingNotice: (kind: StatusKind, key: String)? {
        // A refused token is not sent again by the list. Only the connection test asks the server again.
        if listing.refused {
            return (kind: StatusKind.warning, key: "sensors.error.auth")
        }
        guard let result = listing.result else {
            return (kind: StatusKind.neutral, key: "sensors.add.listing")
        }
        if let key = SensorDisplay.errorKey(result.error) {
            // A refused listing still lets the user type an entity ID, so it is a warning rather than an error.
            let kindForError = result.error == "subscribe_denied" ? StatusKind.warning : StatusKind.error
            return (kind: kindForError, key: key)
        }
        if result.state == "failed" {
            return (kind: StatusKind.error, key: "sensors.error.unreachable")
        }
        if result.state != "connected" {
            return (kind: StatusKind.neutral, key: "sensors.add.listing")
        }
        // The notice follows the rows on screen, so a search that matches nothing says so too.
        if visibleEntities.isEmpty {
            return (kind: StatusKind.neutral, key: "sensors.add.empty")
        }
        return nil
    }

    /// Whether Add may save the sensor: a valid entity ID with a valid name, and room left in the list.
    private var canAdd: Bool {
        guard let chosenEntityID, sensorCount < SensorSettings.maxItems else { return false }
        return SensorSettings.isValidEntityID(chosenEntityID) && SensorSettings.isValidName(name)
    }

    var body: some View {
        VStack(spacing: 0) {
            Text(AppText.string("sensors.add.title", locale: locale))
                .font(.headline)
                .padding(.top, 16)
            Form {
                searchSection
                manualSection
                if let chosenEntityID {
                    detailsSection(chosenEntityID)
                }
            }
            .formStyle(.grouped)
            HStack {
                Spacer()
                Button(AppText.string("sensors.cancel", locale: locale)) { dismiss() }
                    .keyboardShortcut(.cancelAction)
                Button(AppText.string("sensors.add.confirm", locale: locale)) { add() }
                    .keyboardShortcut(.defaultAction)
                    .disabled(!canAdd)
            }
            .padding(16)
        }
        // The ideal size is the one the sheet opens at; the minimum lets it fit a small screen.
        .frame(minWidth: 480, idealWidth: 600, minHeight: 440, idealHeight: 520)
        .onAppear {
            let server = core.snapshot.settings?.sensors?.server ?? .defaults
            // A token the server refused is not sent again by opening the list. Only the connection test asks again.
            listing.start(service: service, server: server, refused: core.snapshot.sensors?.error == "auth")
        }
        .onDisappear { listing.stop() }
        .onChange(of: selectedEntityID) { _, id in pickRow(id) }
    }

    // MARK: Sections

    private var searchSection: some View {
        Section {
            TextField(AppText.string("sensors.add.search", locale: locale), text: $search)
            Toggle(AppText.string("sensors.add.showAll", locale: locale), isOn: $showAll)
            if let notice = listingNotice {
                StatusLabel(kind: notice.kind, text: AppText.string(notice.key, locale: locale))
                    .font(.caption)
            }
            // A fixed height, so the list keeps its size while searching and with few or no entities.
            List(visibleEntities, id: \.entityID, selection: $selectedEntityID) { entity in
                entityRow(entity)
                    .listRowSeparator(.visible)
            }
            .frame(height: 240)
            .accessibilityLabel(AppText.string("sensors.add.entities", locale: locale))
            if listing.result?.truncated == true {
                StatusLabel(kind: .warning, text: AppText.string("sensors.add.truncated", locale: locale))
                    .font(.caption)
            }
        } header: {
            Text(AppText.string("sensors.add.entities", locale: locale))
        }
    }

    /// The typed entity ID, behind a button so the list is the main way to choose.
    private var manualSection: some View {
        Section {
            if manualOpen {
                LabeledContent(AppText.string("sensors.add.entityId.label", locale: locale)) {
                    TextField(Self.entityExample, text: entityBinding)
                        .frame(width: 300)
                }
                if !entityText.isEmpty && !SensorSettings.isValidEntityID(entityText) {
                    StatusLabel(kind: .error, text: AppText.string("sensors.add.entityId.invalid", locale: locale))
                        .font(.caption)
                }
            } else {
                Button(AppText.string("sensors.add.typeEntity", locale: locale)) { manualOpen = true }
            }
        }
    }

    /// The kind the entity gives, its name and its current value. The name is the only field the user edits.
    private func detailsSection(_ entityID: String) -> some View {
        Section {
            Text(AppText.string(kind == .boolean ? "sensors.kind.boolean" : "sensors.kind.number", locale: locale))
                .foregroundStyle(.secondary)
            LabeledContent(AppText.string("sensors.add.name", locale: locale)) {
                TextField("", text: $name)
                    .frame(width: 300)
            }
            if let entity = entities.first(where: { $0.entityID == entityID }), !entity.text.isEmpty {
                Text(AppText.string("sensors.add.current", locale: locale)
                    .replacingOccurrences(of: "{0}", with: valueText(entity)))
                    .font(.caption)
                    .monospacedDigit()
                    .foregroundStyle(.secondary)
            }
        }
    }

    private func entityRow(_ entity: SensorBrowseEntity) -> some View {
        HStack(alignment: .firstTextBaseline) {
            VStack(alignment: .leading, spacing: 2) {
                Text(entity.name)
                Text(entity.entityID)
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
            Spacer()
            Text(valueText(entity))
                .foregroundStyle(.secondary)
                .monospacedDigit()
        }
        // Padding gives each row its own height, so the separator between rows is clear.
        .padding(.vertical, 6)
        .contentShape(Rectangle())
    }

    /// The state text of an entity with its unit, when it has one.
    private func valueText(_ entity: SensorBrowseEntity) -> String {
        guard let unit = entity.unit, !unit.isEmpty else { return entity.text }
        return entity.text + " " + unit
    }

    // MARK: Source

    /// The typed field writes the chosen entity only when the user types, so a list pick never runs the typed path.
    private var entityBinding: Binding<String> {
        Binding(get: { entityText }, set: { entityText = $0; typedEntityChanged() })
    }

    /// A typed entity ID that the core accepts becomes the chosen one, and the list selection is cleared. Anything else
    /// clears the choice.
    private func typedEntityChanged() {
        selectedEntityID = nil
        guard SensorSettings.isValidEntityID(entityText) else {
            chosenEntityID = nil
            return
        }
        chooseEntity(entityText)
    }

    /// A row picked in the list becomes the chosen entity and fills the typed field, unless it is already the choice.
    private func pickRow(_ id: String?) {
        guard let id, id != chosenEntityID, entities.contains(where: { $0.entityID == id }) else { return }
        entityText = id
        chooseEntity(id)
    }

    /// Makes the entity the chosen one and sets the kind its domain gives. The name takes the suggestion of the entity (see
    /// `SensorEntityFilter.suggestedName`), but only while the field is empty or still holds the last suggestion.
    private func chooseEntity(_ entityID: String) {
        chosenEntityID = entityID
        kind = SensorKind.forEntityID(entityID) ?? .numeric
        let listedName = entities.first(where: { $0.entityID == entityID })?.name ?? ""
        let next = SensorEntityFilter.suggestedName(entityID: entityID, listedName: listedName)
        name = SensorEntityFilter.nameAfterChoice(current: name, lastSuggestion: suggestedName, suggestion: next)
        suggestedName = next
    }

    // MARK: Save

    /// Adds the sensor to the list and sends it. The sheet closes after a successful add.
    private func add() {
        guard canAdd, let chosenEntityID, let itemKind = SensorKind.forEntityID(chosenEntityID) else { return }
        var sensors = core.snapshot.settings?.sensors ?? .defaults
        let item = SensorItem(id: "", name: name, kind: itemKind, entityID: chosenEntityID)
        // addSensor refuses only what canAdd has already refused, so a nil here changes nothing.
        guard sensors.addSensor(item) != nil else { return }
        core.updateSensors(sensors)
        dismiss()
    }
}

/// Reads the browse session's entity list once a second until the answer is final, while the sheet is open. Stopping it
/// closes the session. A refused token opens no session at all.
private final class SensorEntityList: ObservableObject {
    @Published private(set) var result: SensorBrowseResult?
    /// Set when the server refused the saved token. The list is not read then, because reading it would send the token again.
    @Published private(set) var refused = false
    private var timer: Timer?
    private var service: SensorService?

    /// Opens the browse session with the saved server and starts reading its list, unless the token was refused.
    func start(service: SensorService, server: SensorServer, refused: Bool) {
        stop()
        self.refused = refused
        guard !refused else { return }
        self.service = service
        service.startBrowse(server: server)
        timer = Timer.scheduledTimer(withTimeInterval: 1, repeats: true) { [weak self] _ in
            self?.read()
        }
        read()
    }

    /// Stops the timer and closes the browse session, once.
    func stop() {
        timer?.invalidate()
        timer = nil
        service?.browseStop()
        service = nil
    }

    /// A connected or failed list is final: the session closes after it, so nothing more is read.
    private var isFinal: Bool {
        guard let result else { return false }
        return result.state == "connected" || result.state == "failed"
    }

    private func read() {
        guard !isFinal else {
            timer?.invalidate()
            timer = nil
            return
        }
        service?.browseList { [weak self] list in
            // Only a changed list is assigned, so an unchanged one does not redraw the sheet each second.
            guard let self, self.result != list else { return }
            self.result = list
        }
    }
}
