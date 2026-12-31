import SwiftUI
import Combine

/// The Add sensor sheet: the macOS counterpart of the Windows AddSensorDialog. It lists the topics the server reports,
/// or takes a typed topic, then names the sensor and saves it. However the sheet closes, the browse session ends.
struct AddSensorView: View {
    @ObservedObject var core: CoreBridge
    let service: SensorService
    @Environment(\.dismiss) private var dismiss
    /// The topic list, read once a second while the sheet is open.
    @StateObject private var topics = SensorTopicList()
    @State private var search = ""
    /// The row picked in the list, by its id.
    @State private var selectedID: String?
    /// The source the sensor reads: the picked row, or the typed topic and field. Nil while nothing valid is chosen.
    @State private var chosen: ChosenSource?
    @State private var manualOpen = false
    @State private var topicText = ""
    @State private var fieldText = ""
    @State private var kind: SensorKind = .numeric
    @State private var name = ""
    @State private var presentText = ""
    @State private var absentText = ""
    @State private var availability = ""
    /// The suggestions last written into the fields, so a suggestion replaces only a field the user has not changed.
    @State private var suggested = SensorSuggestion()

    private var locale: String? { core.snapshot.settings?.locale }
    private var sensorCount: Int { core.snapshot.settings?.sensors?.items.count ?? 0 }

    /// Every topic field the browse list reported, in the order it reported them. `body` builds it once per redraw and
    /// hands it to the sections, so no section rebuilds it.
    private var candidates: [SensorCandidate] {
        var result: [SensorCandidate] = []
        for topic in topics.result?.topics ?? [] {
            for field in topic.fields {
                let pair = field.pair ?? []
                result.append(SensorCandidate(
                    topic: topic.topic,
                    field: field.field,
                    text: field.text,
                    numeric: field.kinds.contains("numeric"),
                    boolean: field.kinds.contains("boolean"),
                    present: pair.count == 2 ? pair[0] : nil,
                    absent: pair.count == 2 ? pair[1] : nil,
                    availability: topic.availabilityTopic,
                    receivedAtMs: topic.receivedAtMs
                ))
            }
        }
        return result
    }

    /// The candidates whose topic or field contains the search text, ignoring case.
    private func visibleCandidates(_ list: [SensorCandidate]) -> [SensorCandidate] {
        guard !search.isEmpty else { return list }
        return list.filter { candidate in
            candidate.topic.range(of: search, options: .caseInsensitive) != nil
                || candidate.field.range(of: search, options: .caseInsensitive) != nil
        }
    }

    /// The candidate that the chosen source names, found in `list`, or nil.
    private func chosenCandidate(in list: [SensorCandidate]) -> SensorCandidate? {
        guard let chosen else { return nil }
        return list.first { $0.topic == chosen.topic && $0.field == chosen.field }
    }

    /// The kinds the chosen source allows. A field the list knows allows only the kinds its messages fit; a typed one
    /// allows both. The type list shows only these, where the Windows dialog disables the others.
    private func allowedKinds(for source: SensorCandidate?) -> [SensorKind] {
        guard let source else { return [.numeric, .boolean] }
        var kinds: [SensorKind] = []
        if source.numeric { kinds.append(.numeric) }
        if source.boolean { kinds.append(.boolean) }
        return kinds
    }

    /// Why the list is empty or incomplete, as the Windows listing line says it. Nil when the list is up to date.
    private func listingNotice(in list: [SensorCandidate]) -> (kind: StatusKind, key: String)? {
        let result = topics.result
        if result?.error == "subscribe_denied" {
            // The server refuses the wildcard subscription that lists topics. The user can still type a topic.
            return (kind: StatusKind.warning, key: "sensors.add.refused")
        }
        if let key = SensorDisplay.errorKey(result?.error) {
            return (kind: StatusKind.error, key: key)
        }
        if result?.state == "disconnected" {
            return (kind: StatusKind.warning, key: "sensors.state.disconnected")
        }
        if result?.state != "connected" || list.isEmpty {
            return (kind: StatusKind.neutral, key: "sensors.add.listing")
        }
        return nil
    }

    /// Whether Add may save the sensor: the same checks as the Windows dialog, and room left in the list.
    private func canAdd(source: SensorCandidate?) -> Bool {
        guard let chosen, sensorCount < SensorSettings.maxItems else { return false }
        guard SensorSettings.isValidTopic(chosen.topic), SensorSettings.isValidField(chosen.field) else { return false }
        guard allowedKinds(for: source).contains(kind) else { return false }
        guard SensorSettings.isValidAvailabilityTopic(availability), SensorSettings.isValidName(name) else { return false }
        return kind != .boolean || SensorSettings.isValidBooleanPair(presentText, absentText)
    }

    var body: some View {
        // The list is built once per redraw; the sections, the listing notice and the Add button all read these two values.
        let list = candidates
        let source = chosenCandidate(in: list)
        VStack(spacing: 0) {
            Text(AppText.string("sensors.add.title", locale: locale))
                .font(.headline)
                .padding(.top, 16)
            Form {
                searchSection(list)
                manualSection
                if chosen != nil {
                    detailsSection(source)
                }
            }
            .formStyle(.grouped)
            HStack {
                Spacer()
                Button(AppText.string("sensors.cancel", locale: locale)) { dismiss() }
                    .keyboardShortcut(.cancelAction)
                Button(AppText.string("sensors.add.confirm", locale: locale)) { add() }
                    .keyboardShortcut(.defaultAction)
                    .disabled(!canAdd(source: source))
            }
            .padding(16)
        }
        .frame(width: 540, height: 620)
        .onAppear {
            topics.start(service: service, server: core.snapshot.settings?.sensors?.server ?? .defaults)
        }
        .onDisappear { topics.stop() }
        .onChange(of: selectedID) { _, id in pickRow(id) }
        .onChange(of: kind) { _, new in
            if new == .boolean { fillPairIfEmpty() }
        }
    }

    // MARK: Sections

    private func searchSection(_ list: [SensorCandidate]) -> some View {
        Section {
            TextField(AppText.string("sensors.add.search", locale: locale), text: $search)
            if let notice = listingNotice(in: list) {
                StatusLabel(kind: notice.kind, text: AppText.string(notice.key, locale: locale))
                    .font(.caption)
            }
            List(visibleCandidates(list), id: \.id, selection: $selectedID) { candidate in
                candidateRow(candidate)
            }
            .frame(height: 200)
            .accessibilityLabel(AppText.string("sensors.add.topics", locale: locale))
            if topics.result?.truncated == true {
                Text(AppText.string("sensors.add.truncated", locale: locale))
                    .font(.caption)
                    .foregroundStyle(.secondary)
            }
        } header: {
            Text(AppText.string("sensors.add.topics", locale: locale))
        }
    }

    private var manualSection: some View {
        Section {
            if manualOpen {
                LabeledContent(AppText.string("sensors.add.topic", locale: locale)) {
                    TextField("", text: topicBinding)
                        .frame(width: 300)
                }
                LabeledContent(AppText.string("sensors.add.field", locale: locale)) {
                    TextField("", text: fieldBinding)
                        .frame(width: 300)
                }
            } else {
                Button(AppText.string("sensors.add.typeTopic", locale: locale)) { manualOpen = true }
            }
        }
    }

    private func detailsSection(_ source: SensorCandidate?) -> some View {
        Section {
            Picker(AppText.string("sensors.add.type", locale: locale), selection: $kind) {
                ForEach(allowedKinds(for: source), id: \.self) { option in
                    Text(AppText.string(option == .boolean ? "sensors.kind.boolean" : "sensors.kind.number", locale: locale))
                        .tag(option)
                }
            }
            LabeledContent(AppText.string("sensors.add.name", locale: locale)) {
                TextField("", text: $name)
                    .frame(width: 300)
            }
            if kind == .boolean {
                LabeledContent(AppText.string("sensors.add.present", locale: locale)) {
                    TextField("", text: $presentText)
                        .frame(width: 300)
                }
                LabeledContent(AppText.string("sensors.add.absent", locale: locale)) {
                    TextField("", text: $absentText)
                        .frame(width: 300)
                }
            }
            LabeledContent(AppText.string("sensors.add.availability", locale: locale)) {
                TextField("", text: $availability)
                    .frame(width: 300)
            }
            if let source {
                // The arrival age is read again every second, as the Sensors page reads its "last received" line.
                TimelineView(.periodic(from: .now, by: 1)) { _ in
                    currentValue(source)
                }
            }
        }
    }

    /// The current value of the chosen field, and when its topic last had a message. The arrival line shows only when the
    /// core sends the time, so a missing time is never read as "not received yet".
    private func currentValue(_ source: SensorCandidate) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            if !source.text.isEmpty {
                Text(AppText.string("sensors.add.current", locale: locale).replacingOccurrences(of: "{0}", with: source.text))
            }
            if let receivedAtMs = source.receivedAtMs {
                Text(SensorDisplay.receivedText(receivedAtMs: receivedAtMs, nowMs: service.nowMs(), locale: locale))
            }
        }
        .font(.caption)
        .foregroundStyle(.secondary)
    }

    private func candidateRow(_ candidate: SensorCandidate) -> some View {
        VStack(alignment: .leading, spacing: 2) {
            Text(candidate.topic)
            if !candidate.field.isEmpty {
                Text(candidate.field)
            }
            Text(candidate.text)
                .font(.caption)
                .foregroundStyle(.secondary)
        }
    }

    // MARK: Source

    /// The manual fields write the source only when the user types, so a list pick never runs the typed path.
    private var topicBinding: Binding<String> {
        Binding(get: { topicText }, set: { topicText = $0; typedSourceChanged() })
    }

    private var fieldBinding: Binding<String> {
        Binding(get: { fieldText }, set: { fieldText = $0; typedSourceChanged() })
    }

    private func typedSourceChanged() {
        guard SensorSettings.isValidTopic(topicText), SensorSettings.isValidField(fieldText) else {
            chosen = nil
            return
        }
        chooseSource(topic: topicText, field: fieldText, fromList: false)
    }

    /// A row picked in the list becomes the source and fills the manual fields, unless it is already the source.
    private func pickRow(_ id: String?) {
        guard let id, let picked = candidates.first(where: { $0.id == id }) else { return }
        if let chosen, chosen.topic == picked.topic, chosen.field == picked.field { return }
        topicText = picked.topic
        fieldText = picked.field
        chooseSource(topic: picked.topic, field: picked.field, fromList: true)
    }

    /// Makes the source the chosen one, sets its kind and fills the suggestions, as the Windows dialog does. A list pick
    /// overwrites the suggestions; a typed source fills only the fields that are empty or still hold the last suggestion.
    private func chooseSource(topic: String, field: String, fromList: Bool) {
        chosen = ChosenSource(topic: topic, field: field)
        let source = candidate(topic: topic, field: field)
        let numericAllowed = source?.numeric ?? true
        let booleanAllowed = source?.boolean ?? true
        let kindAllowed = (kind == .numeric && numericAllowed) || (kind == .boolean && booleanAllowed)
        if fromList || !kindAllowed {
            if numericAllowed {
                kind = .numeric
            } else if booleanAllowed {
                kind = .boolean
            }
        }

        var next = SensorSuggestion()
        next.name = SensorDisplay.defaultName(topic: topic, field: field)
        if let present = source?.present, let absent = source?.absent {
            next.present = present
            next.absent = absent
        } else {
            next.present = "true"
            next.absent = "false"
        }
        next.availability = source?.availability ?? ""
        let previous = suggested
        name = applySuggestion(name, previous: previous.name, next: next.name, force: fromList)
        presentText = applySuggestion(presentText, previous: previous.present, next: next.present, force: fromList)
        absentText = applySuggestion(absentText, previous: previous.absent, next: next.absent, force: fromList)
        availability = applySuggestion(availability, previous: previous.availability, next: next.availability, force: fromList)
        suggested = next
    }

    /// A boolean sensor needs its two texts. They are filled only where the user has not typed one.
    private func fillPairIfEmpty() {
        presentText = applySuggestion(presentText, previous: "", next: suggested.present, force: false)
        absentText = applySuggestion(absentText, previous: "", next: suggested.absent, force: false)
    }

    /// A suggestion replaces a text that is empty, still holds the previous suggestion, or when a list pick forces it.
    private func applySuggestion(_ current: String, previous: String, next: String, force: Bool) -> String {
        (force || current.isEmpty || current == previous) ? next : current
    }

    private func candidate(topic: String, field: String) -> SensorCandidate? {
        candidates.first { $0.topic == topic && $0.field == field }
    }

    // MARK: Save

    /// Adds the sensor to the list and sends it. The sheet closes after a successful add.
    private func add() {
        let source = chosenCandidate(in: candidates)
        guard canAdd(source: source), let chosen else { return }
        var sensors = core.snapshot.settings?.sensors ?? .defaults
        let boolean = kind == .boolean
        let item = SensorItem(
            id: "",
            name: name,
            kind: kind,
            topic: chosen.topic,
            field: chosen.field,
            availabilityTopic: availability,
            present: boolean ? presentText : nil,
            absent: boolean ? absentText : nil
        )
        // addSensor refuses only what canAdd has already refused, so a nil here changes nothing.
        guard sensors.addSensor(item) != nil else { return }
        core.updateSensors(sensors)
        dismiss()
    }
}

/// One topic field the browse list reported, with the kinds its messages fit, the texts it suggests and the time of the
/// topic's last message when the core sent it.
private struct SensorCandidate: Identifiable {
    let topic: String
    let field: String
    let text: String
    let numeric: Bool
    let boolean: Bool
    let present: String?
    let absent: String?
    let availability: String?
    let receivedAtMs: Int?

    var id: String { topic + "\n" + field }
}

/// The topic and field the new sensor reads.
private struct ChosenSource: Equatable {
    let topic: String
    let field: String
}

/// The texts the sheet suggested last, so the next suggestion knows which fields still hold them.
private struct SensorSuggestion: Equatable {
    var name = ""
    var present = ""
    var absent = ""
    var availability = ""
}

/// Reads the browse session's topic list once a second while the sheet is open. Stopping it closes the session.
private final class SensorTopicList: ObservableObject {
    @Published private(set) var result: SensorBrowseResult?
    private var timer: Timer?
    private var service: SensorService?

    /// Opens the browse session with the saved server and starts reading its list.
    func start(service: SensorService, server: SensorServer) {
        stop()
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

    private func read() {
        service?.browseList { [weak self] list in
            // Only a changed list is assigned, so an unchanged one does not redraw the sheet each second.
            guard let self, self.result != list else { return }
            self.result = list
        }
    }
}
