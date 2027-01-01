import Foundation

// The `sensors` settings object, the `sensors` snapshot key, the entity browse result and the editing rules of the
// Sensors page. Pure: nothing here logs an address, token, entity ID or name.

// MARK: - Settings

/// The Home Assistant server the sensors are read from. Mirrors `settings.sensors.server`. `url` is the normalized address
/// the core returns (`http://host[:port]` or `https://host[:port]`), or empty.
struct SensorServer: Equatable {
    var enabled: Bool
    var url: String

    /// The core's defaults: disabled, no address.
    static let defaults = SensorServer(enabled: false, url: "")

    /// The longest address the core keeps, in UTF-8 bytes.
    static let maximumURLBytes = 300

    /// Whether the server can be saved: the address fits, and it is present while the server is enabled. The address
    /// itself is normalized by the core (`HaBridge.normalizedURL`) before it is saved.
    var isValid: Bool {
        url.utf8.count <= SensorServer.maximumURLBytes && (!enabled || !url.isEmpty)
    }

    /// The `server` object, exactly as the core reads it. The token is never part of it.
    var json: [String: Any] {
        ["enabled": enabled, "url": url]
    }
}

extension SensorServer: Decodable {
    private enum CodingKeys: String, CodingKey {
        case enabled, url
    }

    /// Every key is optional on decode and takes its default when it is absent.
    init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        enabled = try container.decodeIfPresent(Bool.self, forKey: .enabled) ?? false
        url = try container.decodeIfPresent(String.self, forKey: .url) ?? ""
    }
}

/// The two kinds of sensor: a number, or yes or no. The kind follows the domain of the entity the sensor reads.
enum SensorKind: String, Equatable {
    case numeric
    case boolean

    /// The kind an entity ID has by its domain, or nil for a domain no sensor can use. The lists are the core's.
    static func forEntityID(_ entityID: String) -> SensorKind? {
        guard let domain = SensorItem.domain(of: entityID) else { return nil }
        switch domain {
        case "sensor", "number", "input_number": return .numeric
        case "binary_sensor", "input_boolean", "person", "device_tracker": return .boolean
        default: return nil
        }
    }
}

/// One configured sensor, as in `settings.sensors.items`. `entityID` is the Home Assistant entity it reads.
struct SensorItem: Equatable {
    var id: String
    var name: String
    var kind: SensorKind
    var entityID: String

    /// The domain of an entity ID (the text before the first dot), or nil when there is no dot.
    static func domain(of entityID: String) -> String? {
        guard let dot = entityID.firstIndex(of: ".") else { return nil }
        return String(entityID[..<dot])
    }

    /// The `items` entry, exactly as the core reads it.
    var json: [String: Any] {
        ["id": id, "name": name, "kind": kind.rawValue, "entity_id": entityID]
    }
}

extension SensorItem: Decodable {
    private enum CodingKeys: String, CodingKey {
        case id, name, kind
        case entityID = "entity_id"
    }

    /// `id`, `name`, `kind` and `entity_id` are required. An unknown kind fails the item, so the whole object is refused.
    init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        id = try container.decode(String.self, forKey: .id)
        name = try container.decode(String.self, forKey: .name)
        let kindText = try container.decode(String.self, forKey: .kind)
        guard let parsedKind = SensorKind(rawValue: kindText) else {
            throw DecodingError.dataCorruptedError(forKey: .kind, in: container,
                                                   debugDescription: "Unknown sensor kind")
        }
        kind = parsedKind
        entityID = try container.decode(String.self, forKey: .entityID)
    }
}

/// One point of a brightness curve: a sensor value and the brightness (1 to 100) it maps to.
struct SensorCurvePoint: Decodable, Equatable {
    var value: Double
    var brightness: Int
}

/// The sensor settings of one monitor. `sensorID` is the source of its brightness, or nil; `curves` is keyed by
/// numeric sensor id.
struct SensorMonitor: Equatable {
    var sensorID: String?
    var curves: [String: [SensorCurvePoint]]

    /// The monitor entry, exactly as the core reads it.
    var json: [String: Any] {
        var encodedCurves: [String: Any] = [:]
        for (curveSensorID, points) in curves {
            encodedCurves[curveSensorID] = points.map { point -> [String: Any] in
                ["value": point.value, "brightness": point.brightness]
            }
        }
        return ["sensor_id": nullableText(sensorID), "curves": encodedCurves]
    }
}

extension SensorMonitor: Decodable {
    private enum CodingKeys: String, CodingKey {
        case sensorID = "sensor_id"
        case curves
    }

    init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        sensorID = try container.decodeIfPresent(String.self, forKey: .sensorID)
        curves = try container.decodeIfPresent([String: [SensorCurvePoint]].self, forKey: .curves) ?? [:]
    }
}

/// Where presence comes from. `camera` leaves the sensor out; the other two use it.
enum SensorPresenceSource: String, Equatable {
    case camera
    case sensor
    case cameraAndSensor = "camera_and_sensor"
}

/// The `settings.sensors` object. The core's defaults are the values of `defaults`.
struct SensorSettings: Equatable {
    var server: SensorServer
    var items: [SensorItem]
    /// Whether the brightness of the monitors follows sensors (the "Sensor" choice of the brightness source).
    var brightnessEnabled: Bool
    var monitors: [String: SensorMonitor]
    var presenceSource: SensorPresenceSource
    var presenceSensorID: String?
    var absenceWaitSeconds: Int

    /// The core's defaults. The core omits the whole object from settings.json while it equals these.
    static let defaults = SensorSettings(server: .defaults, items: [], brightnessEnabled: false, monitors: [:],
                                         presenceSource: .camera, presenceSensorID: nil, absenceWaitSeconds: 5)

    /// The most sensors the core accepts.
    static let maxItems = 32
    /// The longest sensor name, in characters after trimming.
    static let maxNameLength = 64

    /// The `settings.sensors` object, exactly as the core accepts it. An absent sensor id is sent as null.
    var json: [String: Any] {
        var monitorsJSON: [String: Any] = [:]
        for (monitorID, monitor) in monitors {
            monitorsJSON[monitorID] = monitor.json
        }
        return [
            "server": server.json,
            "items": items.map { $0.json },
            "brightness_enabled": brightnessEnabled,
            "monitors": monitorsJSON,
            "presence_source": presenceSource.rawValue,
            "presence_sensor_id": nullableText(presenceSensorID),
            "absence_wait_s": absenceWaitSeconds
        ]
    }
}

extension SensorSettings: Decodable {
    private enum CodingKeys: String, CodingKey {
        case server, items, monitors
        case brightnessEnabled = "brightness_enabled"
        case presenceSource = "presence_source"
        case presenceSensorID = "presence_sensor_id"
        case absenceWaitSeconds = "absence_wait_s"
    }

    /// Every key is optional on decode and takes its default when it is absent. An unknown presence source reads as
    /// the camera, the default.
    init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        server = try container.decodeIfPresent(SensorServer.self, forKey: .server) ?? .defaults
        items = try container.decodeIfPresent([SensorItem].self, forKey: .items) ?? []
        brightnessEnabled = try container.decodeIfPresent(Bool.self, forKey: .brightnessEnabled) ?? false
        monitors = try container.decodeIfPresent([String: SensorMonitor].self, forKey: .monitors) ?? [:]
        let source = try container.decodeIfPresent(String.self, forKey: .presenceSource) ?? ""
        presenceSource = SensorPresenceSource(rawValue: source) ?? .camera
        presenceSensorID = try container.decodeIfPresent(String.self, forKey: .presenceSensorID)
        absenceWaitSeconds = try container.decodeIfPresent(Int.self, forKey: .absenceWaitSeconds) ?? 5
    }
}

// MARK: - Snapshot (`sensors` key)

/// A sensor's reading: a number for a numeric sensor, a boolean for a boolean one.
enum SensorReading: Equatable {
    case number(Double)
    case bool(Bool)
}

extension SensorReading: Decodable {
    init(from decoder: Decoder) throws {
        let container = try decoder.singleValueContainer()
        if let flag = try? container.decode(Bool.self) {
            self = .bool(flag)
        } else {
            self = .number(try container.decode(Double.self))
        }
    }
}

/// The state of one sensor. `status` is `ok`, `waiting`, `offline` or `invalid`; `value` is set only when `ok`.
/// `live` is false when the last message was a retained one.
struct SensorValue: Decodable, Equatable {
    var id: String
    var status: String
    var value: SensorReading?
    var live: Bool
    var receivedAtMs: Int?

    enum CodingKeys: String, CodingKey {
        case id, status, value, live
        case receivedAtMs = "received_at_ms"
    }
}

/// The `sensors` key of a snapshot. `connection` is `disabled`, `connecting`, `connected` or `disconnected`.
/// `nextTickInMs` is nil when no tick is needed.
struct SensorsSnapshot: Decodable, Equatable {
    var connection: String
    var error: String?
    var nextTickInMs: Int?
    var values: [SensorValue]

    enum CodingKeys: String, CodingKey {
        case connection, error, values
        case nextTickInMs = "next_tick_in_ms"
    }
}

// MARK: - Presence (`presence` key)

/// The `presence` object of a snapshot: which source decides presence, and what it says now. A snapshot without it reads as
/// `CorePresence.camera`, the camera with nothing known.
struct CorePresence: Equatable {
    var source: SensorPresenceSource
    /// present, absent, waiting (absence not confirmed yet), unknown or off.
    var state: String
    /// camera, sensor or both; nil when the core sends null.
    var by: String?
    /// nil, or no_sensor, server_disconnected, sensor_offline, sensor_waiting or sensor_invalid.
    var problem: String?

    static let camera = CorePresence(source: .camera, state: "unknown", by: nil, problem: nil)
}

extension CorePresence: Decodable {
    enum CodingKeys: String, CodingKey { case source, state, by, problem }

    /// Every key is optional on decode and takes its default when absent. An unknown source reads as the camera, as the
    /// sensor settings read it.
    init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        let source = try container.decodeIfPresent(String.self, forKey: .source) ?? ""
        self.source = SensorPresenceSource(rawValue: source) ?? .camera
        state = try container.decodeIfPresent(String.self, forKey: .state) ?? "unknown"
        by = try container.decodeIfPresent(String.self, forKey: .by)
        problem = try container.decodeIfPresent(String.self, forKey: .problem)
    }
}

extension CorePresence {
    /// Whether the sensor counts someone as present now: a present state, or a waiting one that has not confirmed absence yet.
    var detected: Bool { state == "present" || state == "waiting" }

    /// The localization key of the presence text. An unknown state reads as the named problem when there is one.
    var stateKey: String {
        switch state {
        case "present": return "flyout.presence.detected"
        case "absent": return "flyout.presence.absent"
        case "waiting": return "flyout.presence.waiting"
        case "off": return "flyout.presence.off"
        default: return problemKey ?? "flyout.presence.unknown"
        }
    }

    /// The localization key of the problem text, or nil when there is no problem or this build does not name it.
    var problemKey: String? {
        switch problem ?? "" {
        case "no_sensor": return "flyout.presence.noSensor"
        case "server_disconnected": return "flyout.presence.serverDisconnected"
        case "sensor_offline": return "flyout.presence.sensorOffline"
        case "sensor_waiting": return "flyout.presence.sensorWaiting"
        case "sensor_invalid": return "flyout.presence.sensorInvalid"
        default: return nil
        }
    }

    /// Whether the attention dot shows: a named problem other than sensor_waiting, which is only a wait.
    var needsAttention: Bool { problemKey != nil && problem != "sensor_waiting" }
}

// MARK: - Browse (entity list)

/// One entity that the browse session listed. `kind` is numeric or boolean; `deviceClass` and `unit` are nil when the
/// entity has none; `text` is its state as the core reports it; `relevant` marks the entities the list shows by default.
struct SensorBrowseEntity: Equatable {
    var entityID: String
    var name: String
    var kind: SensorKind
    var deviceClass: String?
    var unit: String?
    var text: String
    var relevant: Bool
}

extension SensorBrowseEntity: Decodable {
    private enum CodingKeys: String, CodingKey {
        case entityID = "entity_id"
        case name, kind, unit, text, relevant
        case deviceClass = "device_class"
    }

    /// Every field the core sends is required except `device_class` and `unit`, which may be null.
    init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        entityID = try container.decode(String.self, forKey: .entityID)
        name = try container.decode(String.self, forKey: .name)
        let kindText = try container.decode(String.self, forKey: .kind)
        guard let parsedKind = SensorKind(rawValue: kindText) else {
            throw DecodingError.dataCorruptedError(forKey: .kind, in: container,
                                                   debugDescription: "Unknown sensor kind")
        }
        kind = parsedKind
        deviceClass = try container.decodeIfPresent(String.self, forKey: .deviceClass)
        unit = try container.decodeIfPresent(String.self, forKey: .unit)
        text = try container.decode(String.self, forKey: .text)
        relevant = try container.decode(Bool.self, forKey: .relevant)
    }
}

/// The browse value of the Home Assistant core: the entity list, and whether the limits cut it short.
struct SensorBrowseResult: Decodable, Equatable {
    var state: String
    var error: String?
    var truncated: Bool
    var entities: [SensorBrowseEntity]
}

// MARK: - Editing rules

/// What removing or changing a sensor would affect: the monitors that use it for brightness, and whether presence uses it.
struct SensorUsage: Equatable {
    /// Monitor IDs that take their brightness from this sensor or hold curve points for it, sorted. Counted whatever the
    /// brightness source is, so removing the sensor asks first.
    var monitorIDs: [String]
    /// True when presence uses this sensor, in the sensor or camera-and-sensor modes.
    var presence: Bool
}

extension SensorSettings {
    /// Whether a sensor name is valid: 1 to 64 characters after trimming, with no control characters.
    static func isValidName(_ name: String) -> Bool {
        let trimmed = trimmedName(name)
        guard (1...maxNameLength).contains(trimmed.count) else { return false }
        return !trimmed.unicodeScalars.contains { CharacterSet.controlCharacters.contains($0) }
    }

    /// The name as stored: surrounding whitespace removed.
    static func trimmedName(_ name: String) -> String {
        name.trimmingCharacters(in: .whitespacesAndNewlines)
    }

    /// The most UTF-8 bytes an entity ID may take, as the core accepts it.
    static let maximumEntityIDBytes = 255

    /// An entity ID as the core accepts it: `<domain>.<object>`, with both parts of one or more letters a to z, digits
    /// or underscores, at most 255 bytes, and a domain that a sensor can use. Upper-case letters are refused.
    static func isValidEntityID(_ entityID: String) -> Bool {
        guard entityID.utf8.count <= maximumEntityIDBytes else { return false }
        let parts = entityID.split(separator: ".", omittingEmptySubsequences: false)
        guard parts.count == 2, parts.allSatisfy({ part in !part.isEmpty && part.utf8.allSatisfy({ isEntityIDByte($0) }) })
        else {
            return false
        }
        return SensorKind.forEntityID(entityID) != nil
    }

    /// One byte of an entity ID part: a to z, 0 to 9 or an underscore.
    private static func isEntityIDByte(_ byte: UInt8) -> Bool {
        (97...122).contains(byte) || (48...57).contains(byte) || byte == 95
    }

    /// A new sensor id: "s-" and 8 random lowercase hex digits.
    static func makeID() -> String {
        String(format: "s-%08x", UInt32.random(in: 0...UInt32.max))
    }

    /// Appends `item` under a new id and returns that id. The id in `item` is ignored, and the name is stored trimmed.
    /// Returns nil, and changes nothing, when the list is full, the name is invalid, or no unused id turns up in 16
    /// draws.
    @discardableResult
    mutating func addSensor(_ item: SensorItem, makeID: () -> String = SensorSettings.makeID) -> String? {
        guard items.count < SensorSettings.maxItems, SensorSettings.isValidName(item.name) else { return nil }
        for _ in 0..<16 {
            let id = makeID()
            guard !items.contains(where: { $0.id == id }) else { continue }
            var stored = item
            stored.id = id
            stored.name = SensorSettings.trimmedName(item.name)
            items.append(stored)
            return id
        }
        return nil
    }

    /// Renames a sensor. Returns false, and changes nothing, when the id is unknown or the name is invalid.
    @discardableResult
    mutating func renameSensor(id: String, to name: String) -> Bool {
        guard SensorSettings.isValidName(name), let index = items.firstIndex(where: { $0.id == id }) else {
            return false
        }
        items[index].name = SensorSettings.trimmedName(name)
        return true
    }

    /// Removes a sensor and everything that pointed at it: its curves in every monitor, every monitor whose source it
    /// was, and the presence sensor. The presence source itself is kept. Monitors left with neither a source nor a
    /// curve are dropped.
    mutating func removeSensor(id: String) {
        items.removeAll { $0.id == id }
        for monitorID in Array(monitors.keys) {
            guard var monitor = monitors[monitorID] else { continue }
            monitor.curves[id] = nil
            if monitor.sensorID == id {
                monitor.sensorID = nil
            }
            if monitor.sensorID == nil && monitor.curves.isEmpty {
                monitors[monitorID] = nil
            } else {
                monitors[monitorID] = monitor
            }
        }
        if presenceSensorID == id {
            presenceSensorID = nil
        }
    }

    /// The monitors and the presence decision that use a sensor. A monitor uses the sensor when it is the monitor's
    /// brightness source or holds curve points for it, whether or not sensor brightness is on.
    func usage(of sensorID: String) -> SensorUsage {
        let monitorIDs = monitors
            .filter { $0.value.sensorID == sensorID || !($0.value.curves[sensorID] ?? []).isEmpty }
            .keys
            .sorted()
        let presence = presenceSource != .camera && presenceSensorID == sensorID
        return SensorUsage(monitorIDs: monitorIDs, presence: presence)
    }

    /// The limits of a curve point's brightness and of the curves, as the core accepts them.
    static let minBrightness = 1
    static let maxBrightness = 100
    static let maxPointsPerCurve = 32
    static let maxCurvesPerMonitor = 16

    /// A brightness typed in a field: a whole number from 1 to 100, with spaces around it. A fraction such as "42.5" is
    /// refused, because the sliders only make whole percents. Nil for anything else.
    static func parseBrightness(_ text: String) -> Int? {
        guard let typed = Int(text.trimmingCharacters(in: .whitespaces)),
              (minBrightness...maxBrightness).contains(typed) else {
            return nil
        }
        return typed
    }

    /// Whether the id names a numeric sensor of the list.
    func isNumericSensor(_ sensorID: String) -> Bool {
        items.contains { $0.id == sensorID && $0.kind == .numeric }
    }

    /// The sensors of one kind, in list order.
    func sensorsOfKind(_ kind: SensorKind) -> [SensorItem] {
        items.filter { $0.kind == kind }
    }

    /// Sets the presence source. When the sensor takes part and the chosen yes-or-no sensor is missing or is no longer one,
    /// the only yes-or-no sensor is chosen. With none, or with several, none is chosen for the user.
    mutating func choosePresenceSource(_ source: SensorPresenceSource) {
        presenceSource = source
        guard source.usesSensor else { return }
        let booleans = sensorsOfKind(.boolean)
        if let chosen = presenceSensorID, booleans.contains(where: { $0.id == chosen }) {
            return
        }
        presenceSensorID = booleans.count == 1 ? booleans[0].id : nil
    }

    /// Chooses the numeric sensor of one monitor, or none. An unknown or yes-or-no id changes nothing. The monitor keeps
    /// its curves, because each sensor keeps its own points. A monitor left with neither a sensor nor curves is dropped.
    mutating func setMonitorSensor(monitorID: String, sensorID: String?) {
        if let sensorID, !isNumericSensor(sensorID) {
            return
        }
        guard var monitor = monitors[monitorID] else {
            if let sensorID {
                monitors[monitorID] = SensorMonitor(sensorID: sensorID, curves: [:])
            }
            return
        }
        monitor.sensorID = sensorID
        if monitor.sensorID == nil && monitor.curves.isEmpty {
            monitors[monitorID] = nil
        } else {
            monitors[monitorID] = monitor
        }
    }

    /// The points of one monitor's curve for one numeric sensor, sorted by value. Empty when there are none.
    func curve(monitorID: String, sensorID: String) -> [SensorCurvePoint] {
        (monitors[monitorID]?.curves[sensorID] ?? []).sorted { $0.value < $1.value }
    }

    /// Adds a point to one numeric sensor's curve of a monitor, sorted by value. A value already on the curve takes the new
    /// brightness. Returns false, and changes nothing, when the sensor is not a numeric item, the value is not finite, the
    /// brightness is outside 1 to 100, the curve already holds 32 points, or the monitor would hold more than 16 curves.
    @discardableResult
    mutating func addCurvePoint(monitorID: String, sensorID: String, value: Double, brightness: Int) -> Bool {
        guard isNumericSensor(sensorID), value.isFinite,
              (SensorSettings.minBrightness...SensorSettings.maxBrightness).contains(brightness) else {
            return false
        }
        if let existing = monitors[monitorID]?.curves[sensorID] {
            let replaces = existing.contains { $0.value == value }
            guard replaces || existing.count < SensorSettings.maxPointsPerCurve else { return false }
        } else {
            guard (monitors[monitorID]?.curves.count ?? 0) < SensorSettings.maxCurvesPerMonitor else { return false }
        }
        var monitor = monitors[monitorID] ?? SensorMonitor(sensorID: nil, curves: [:])
        var points = monitor.curves[sensorID] ?? []
        if let index = points.firstIndex(where: { $0.value == value }) {
            points[index].brightness = brightness
        } else {
            let position = points.firstIndex { $0.value > value } ?? points.count
            points.insert(SensorCurvePoint(value: value, brightness: brightness), at: position)
        }
        monitor.curves[sensorID] = points
        monitors[monitorID] = monitor
        return true
    }

    /// Whether addCurvePoint would accept the same point. Changes nothing.
    func canAddCurvePoint(monitorID: String, sensorID: String, value: Double, brightness: Int) -> Bool {
        var copy = self
        return copy.addCurvePoint(monitorID: monitorID, sensorID: sensorID, value: value, brightness: brightness)
    }

    /// Removes the point with this value from one numeric sensor's curve. An emptied curve is dropped, and so is a monitor
    /// entry left with neither a sensor nor curves. Returns false when there is no such point.
    @discardableResult
    mutating func removeCurvePoint(monitorID: String, sensorID: String, value: Double) -> Bool {
        guard var monitor = monitors[monitorID], var points = monitor.curves[sensorID],
              let index = points.firstIndex(where: { $0.value == value }) else {
            return false
        }
        points.remove(at: index)
        if points.isEmpty {
            monitor.curves[sensorID] = nil
        } else {
            monitor.curves[sensorID] = points
        }
        if monitor.sensorID == nil && monitor.curves.isEmpty {
            monitors[monitorID] = nil
        } else {
            monitors[monitorID] = monitor
        }
        return true
    }

    /// A sensor number as text: three decimals with the trailing zeros and the point removed ("12", "0.5"). A non-finite
    /// number reads as "", and a negative zero as "0".
    static func numberText(_ value: Double) -> String {
        guard value.isFinite else { return "" }
        var text = String(format: "%.3f", value)
        while text.hasSuffix("0") && text.contains(".") {
            text.removeLast()
        }
        if text.hasSuffix(".") {
            text.removeLast()
        }
        return text == "-0" ? "0" : text
    }

    /// The grouping separator of a language: pt-BR writes a thousand as "1.000", en-US as "1,000". `language` is the
    /// resolved app language, "pt-BR" or "en-US" (see `AppText.resolvedLanguage`).
    static func groupingSeparator(language: String) -> Character {
        language == "pt-BR" ? "." : ","
    }

    /// The decimal separator of a language, which the edit fields show: a decimal comma in pt-BR, a point in en-US.
    static func decimalSeparator(language: String) -> Character {
        language == "pt-BR" ? "," : "."
    }

    /// A number as an edit field shows it: the numberText digits with the language's decimal separator, so the text
    /// parses back with `parseNumber` in the same language.
    static func editText(_ value: Double, language: String) -> String {
        let separator = decimalSeparator(language: language)
        return String(numberText(value).map { $0 == "." ? separator : $0 })
    }

    /// A number typed in a field. A decimal point or a decimal comma both count, in either language, so "0.125" and
    /// "142,5" are read the same way. Text that looks like a whole number grouped with the language's grouping separator
    /// ("1,000" in en-US, "1.000" in pt-BR) is refused, because it is more likely a thousand than a fraction. Nil for
    /// text that is not a finite number.
    static func parseNumber(_ text: String, language: String) -> Double? {
        let trimmed = text.trimmingCharacters(in: .whitespaces)
        guard !looksGrouped(trimmed, separator: groupingSeparator(language: language)) else { return nil }
        let normalized = trimmed.replacingOccurrences(of: ",", with: ".")
        guard let value = Double(normalized), value.isFinite else { return nil }
        return value
    }

    /// Whether the text has the shape ^-?[1-9]\d{0,2}(S\d{3})+$ for the separator S: a first group of one to three
    /// digits that does not start with zero, then groups of exactly three digits.
    static func looksGrouped(_ text: String, separator: Character) -> Bool {
        let unsigned = text.hasPrefix("-") ? String(text.dropFirst()) : text
        let groups = unsigned.split(separator: separator, omittingEmptySubsequences: false)
        guard groups.count >= 2, let first = groups.first, (1...3).contains(first.count), first.first != "0" else {
            return false
        }
        let allDigits = groups.allSatisfy { group in group.allSatisfy { $0.isASCII && $0.isNumber } }
        return allDigits && groups.dropFirst().allSatisfy { $0.count == 3 }
    }

    /// Replaces the point whose stored value is exactly `oldValue`: the point is found by that value, not by the text it
    /// shows. The new value takes the brightness as adding does, so a value already on the curve takes it too. Returns
    /// false, and changes nothing, when there is no point at `oldValue` or the new point is refused.
    @discardableResult
    mutating func replaceCurvePoint(monitorID: String, sensorID: String, oldValue: Double, value: Double,
                                    brightness: Int) -> Bool {
        var copy = self
        guard copy.removeCurvePoint(monitorID: monitorID, sensorID: sensorID, value: oldValue),
              copy.addCurvePoint(monitorID: monitorID, sensorID: sensorID, value: value, brightness: brightness) else {
            return false
        }
        self = copy
        return true
    }

    /// Whether replaceCurvePoint would accept the same change. Changes nothing.
    func canReplaceCurvePoint(monitorID: String, sensorID: String, oldValue: Double, value: Double, brightness: Int) -> Bool {
        var copy = self
        return copy.replaceCurvePoint(monitorID: monitorID, sensorID: sensorID, oldValue: oldValue, value: value,
                                      brightness: brightness)
    }
}

extension SensorsSnapshot {
    /// The current number of a numeric sensor, or nil when it has no usable number (not ok, or not a number).
    func numericValue(of sensorID: String) -> Double? {
        guard let entry = values.first(where: { $0.id == sensorID }), entry.status == "ok",
              case .number(let number)? = entry.value, number.isFinite else {
            return nil
        }
        return number
    }
}

extension SensorPresenceSource {
    /// Whether the camera takes part in presence: every source but the sensor.
    var usesCamera: Bool { self != .sensor }

    /// Whether the sensor takes part in presence: every source but the camera.
    var usesSensor: Bool { self != .camera }
}

// MARK: - Automatic brightness source

/// The two switch values that a brightness source writes: `ambient_follow_enabled` (the MacBook screen) and
/// `sensors.brightness_enabled` (a sensor).
struct BrightnessSwitches: Equatable {
    var ambientFollow: Bool
    var sensorBrightness: Bool
}

/// The source of the external monitors' brightness that the Automatic brightness page offers.
enum AmbientBrightnessSource: Hashable {
    case off
    case macBookScreen
    case sensor

    /// The source the two switches describe. The sensor switch wins; without it, the MacBook-screen switch decides.
    static func describing(ambientFollow: Bool, sensorBrightness: Bool) -> AmbientBrightnessSource {
        if sensorBrightness {
            return .sensor
        }
        return ambientFollow ? .macBookScreen : .off
    }

    /// The switch values of this source. Sensor keeps the MacBook-screen switch as it is, so going back to the MacBook
    /// screen needs no new calibration.
    func switches(ambientFollow: Bool) -> BrightnessSwitches {
        switch self {
        case .off:
            return BrightnessSwitches(ambientFollow: false, sensorBrightness: false)
        case .macBookScreen:
            return BrightnessSwitches(ambientFollow: true, sensorBrightness: false)
        case .sensor:
            return BrightnessSwitches(ambientFollow: ambientFollow, sensorBrightness: true)
        }
    }

    /// The MacBook screen choice is offered when a built-in screen can be followed, or when it is the current choice.
    static func macBookScreenOffered(available: Bool, current: AmbientBrightnessSource) -> Bool {
        available || current == .macBookScreen
    }
}

/// The status text under a monitor's brightness when a sensor sets it. Nil when there is nothing to say.
enum SensorBrightnessText {
    static func statusKey(sensorFollow: String?, followActive: String?) -> String? {
        switch sensorFollow ?? "" {
        case "not_configured": return "ambient.sensorStatus.notConfigured"
        case "following": return "ambient.sensorStatus.following"
        case "held": return "flyout.sensorHeld"
        case "calibrating": return "ambient.sensorStatus.calibrating"
        case "waiting": return "flyout.sensorWaiting"
        case "fallback": return followActive == "laptop" ? "flyout.sensorFallbackLaptop" : "flyout.sensorFallbackManual"
        default: return nil
        }
    }
}

/// The line under a monitor's light sensor on the Automatic brightness page: the number the sensor reads, or its status when it
/// has no usable number. The status text itself is the Sensors page's (`SensorDisplay.valueText`), so this type only decides.
enum SensorReadingLine: Equatable {
    /// The sensor has a usable number, shown as the current reading.
    case number(Double)
    /// No usable number. Carries the sensor's value, or nil when the snapshot has no entry for it.
    case status(SensorValue?)

    /// The line for one numeric sensor. A sensor with no usable number, a missing entry or a missing snapshot gives a status.
    static func choose(sensorID: String, in sensors: SensorsSnapshot?) -> SensorReadingLine {
        guard let sensors else { return .status(nil) }
        if let number = sensors.numericValue(of: sensorID) {
            return .number(number)
        }
        return .status(sensors.values.first(where: { $0.id == sensorID }))
    }
}

/// Null for a missing text, so the payload carries an explicit null.
private func nullableText(_ value: String?) -> Any {
    guard let value else { return NSNull() }
    return value
}
