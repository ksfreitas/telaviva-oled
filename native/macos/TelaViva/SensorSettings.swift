import Foundation

// The `sensors` settings object, the `sensors` snapshot key, the topic browse result and the editing rules of the
// Sensors page. Pure: nothing here logs a host, user, password, topic or name.

// MARK: - Settings

/// The MQTT server the sensors are read from. Mirrors `settings.sensors.server`.
struct SensorServer: Equatable {
    var enabled: Bool
    var host: String
    var port: Int
    var username: String
    var tls: Bool

    /// The core's defaults: disabled, no host, port 1883, no user, plain TCP.
    static let defaults = SensorServer(enabled: false, host: "", port: 1_883, username: "", tls: false)

    /// Host: 0 to 253 UTF-8 bytes, with no whitespace or control characters, no "/" (so no scheme) and no "@".
    /// Empty is valid here; `isValid` requires a host while the server is enabled.
    static func isValidHost(_ host: String) -> Bool {
        guard host.utf8.count <= 253 else { return false }
        return !host.unicodeScalars.contains { scalar in
            scalar == "/" || scalar == "@"
                || CharacterSet.whitespacesAndNewlines.contains(scalar)
                || CharacterSet.controlCharacters.contains(scalar)
        }
    }

    /// Port: 1 to 65535.
    static func isValidPort(_ port: Int) -> Bool {
        (1...65_535).contains(port)
    }

    /// Username: 0 to 128 UTF-8 bytes, with no NUL.
    static func isValidUsername(_ username: String) -> Bool {
        username.utf8.count <= 128 && !username.utf8.contains(0)
    }

    /// Whether the server can be saved: every field is valid, and a host is present while the server is enabled.
    var isValid: Bool {
        SensorServer.isValidHost(host) && SensorServer.isValidPort(port)
            && SensorServer.isValidUsername(username) && (!enabled || !host.isEmpty)
    }

    /// The `server` object, exactly as the core reads it. The password is never part of it.
    var json: [String: Any] {
        ["enabled": enabled, "host": host, "port": port, "username": username, "tls": tls]
    }
}

extension SensorServer: Decodable {
    private enum CodingKeys: String, CodingKey {
        case enabled, host, port, username, tls
    }

    /// Every key is optional on decode and takes its default when it is absent.
    init(from decoder: Decoder) throws {
        let container = try decoder.container(keyedBy: CodingKeys.self)
        enabled = try container.decodeIfPresent(Bool.self, forKey: .enabled) ?? false
        host = try container.decodeIfPresent(String.self, forKey: .host) ?? ""
        port = try container.decodeIfPresent(Int.self, forKey: .port) ?? 1_883
        username = try container.decodeIfPresent(String.self, forKey: .username) ?? ""
        tls = try container.decodeIfPresent(Bool.self, forKey: .tls) ?? false
    }
}

/// The two kinds of sensor. A numeric sensor reads a number, a boolean sensor matches its text against `present` and `absent`.
enum SensorKind: String, Equatable {
    case numeric
    case boolean
}

/// One configured sensor, as in `settings.sensors.items`. `field` is "" for the whole message or a JSON Pointer.
/// `present` and `absent` belong to boolean sensors only.
struct SensorItem: Equatable {
    var id: String
    var name: String
    var kind: SensorKind
    var topic: String
    var field: String
    var availabilityTopic: String
    var present: String?
    var absent: String?

    /// The `items` entry, exactly as the core reads it. A numeric sensor carries no `present` or `absent`.
    var json: [String: Any] {
        var object: [String: Any] = [
            "id": id, "name": name, "kind": kind.rawValue, "topic": topic, "field": field,
            "availability_topic": availabilityTopic
        ]
        if kind == .boolean {
            object["present"] = present ?? ""
            object["absent"] = absent ?? ""
        }
        return object
    }
}

extension SensorItem: Decodable {
    private enum CodingKeys: String, CodingKey {
        case id, name, kind, topic, field, present, absent
        case availabilityTopic = "availability_topic"
    }

    /// `id`, `name`, `kind` and `topic` are required. An unknown kind fails the item, so the whole object is refused.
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
        topic = try container.decode(String.self, forKey: .topic)
        field = try container.decodeIfPresent(String.self, forKey: .field) ?? ""
        availabilityTopic = try container.decodeIfPresent(String.self, forKey: .availabilityTopic) ?? ""
        present = try container.decodeIfPresent(String.self, forKey: .present)
        absent = try container.decodeIfPresent(String.self, forKey: .absent)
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

    /// The `settings.sensors` object, exactly as the core accepts it. Numeric sensors carry no `present` or `absent`,
    /// and an absent sensor id is sent as null.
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

// MARK: - Browse (topic list)

/// One field of a topic that the browse session saw. `kinds` lists the sensor kinds the text suits, and `pair` is set
/// when the text is one of two states.
struct SensorBrowseField: Decodable, Equatable {
    var field: String
    var text: String
    var kinds: [String]
    var pair: [String]?
}

/// One topic that the browse session saw, with its fields and the suggested availability topic.
struct SensorBrowseTopic: Decodable, Equatable {
    var topic: String
    var retained: Bool
    var fields: [SensorBrowseField]
    var availabilityTopic: String?

    enum CodingKeys: String, CodingKey {
        case topic, retained, fields
        case availabilityTopic = "availability_topic"
    }
}

/// The browse value of the MQTT core: the list of topics, and whether the limits cut it short.
struct SensorBrowseResult: Decodable, Equatable {
    var state: String
    var error: String?
    var truncated: Bool
    var topics: [SensorBrowseTopic]
}

// MARK: - Editing rules

/// What removing or changing a sensor would affect: the monitors that take their brightness from it, and whether
/// presence uses it.
struct SensorUsage: Equatable {
    /// Monitor IDs whose brightness follows this sensor, sorted. Empty while sensor brightness is off.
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

    /// The monitors and the presence decision that use a sensor. Monitors count only while sensor brightness is on.
    func usage(of sensorID: String) -> SensorUsage {
        let monitorIDs = brightnessEnabled
            ? monitors.filter { $0.value.sensorID == sensorID }.keys.sorted()
            : []
        let presence = presenceSource != .camera && presenceSensorID == sensorID
        return SensorUsage(monitorIDs: monitorIDs, presence: presence)
    }
}

/// Null for a missing text, so the payload carries an explicit null.
private func nullableText(_ value: String?) -> Any {
    guard let value else { return NSNull() }
    return value
}
