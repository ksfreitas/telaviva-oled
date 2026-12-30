import Foundation

/// One instruction from the MQTT core. The driver runs the effects of a reply in order.
enum MqttEffect: Equatable {
    /// Opens a socket to `host` and `port`, with TLS when `tls` is set.
    case open(connection: UInt64, host: String, port: Int, tls: Bool)
    /// Sends `data` on an open connection.
    case send(connection: UInt64, data: Data)
    /// Closes a connection the core no longer needs.
    case close(connection: UInt64)
    /// Passes `json` (a `sensor_state` command) to `tv_submit`.
    case submitCommand(json: String)
}

/// The decoded reply of one MQTT step or receive.
struct MqttResult: Equatable {
    var effects: [MqttEffect] = []
    /// Monotonic milliseconds of the next `tick`, or nil when no timer is needed.
    var nextDeadline: Double?
    /// The topic list after `browse_list`; nil in every other reply.
    var browse: SensorBrowseResult?

    static let empty = MqttResult()

    /// Decodes one reply. Returns nil when the JSON is malformed, an effect is unknown or incomplete, or a hex payload
    /// is not valid hex.
    static func decode(_ data: Data) -> MqttResult? {
        guard let wire = try? JSONDecoder().decode(WireMqttResult.self, from: data) else { return nil }
        var effects: [MqttEffect] = []
        for item in wire.effects {
            guard let effect = item.effect() else { return nil }
            effects.append(effect)
        }
        return MqttResult(effects: effects, nextDeadline: wire.nextDeadline, browse: wire.browse)
    }
}

/// Anything that runs MQTT core steps. `MqttBridge` is the production implementation.
protocol MqttStepping: AnyObject {
    /// Applies one event (a JSON object with a `type` and `now_ms`) and returns the reply, or nil when the step failed.
    func step(_ event: [String: Any]) -> MqttResult?
    /// Applies bytes received on a connection and returns the reply, or nil when the step failed.
    func receive(connection: UInt64, nowMs: Int, data: Data) -> MqttResult?
}

/// Owns the `TvMqtt` handle. Each call encodes its input, runs one core call and decodes the reply. A failed call
/// (a non-OK status, an undecodable reply or an event the core rejects) faults the bridge for good: every later call
/// returns nil without touching the handle, so a broken ABI stops the sensors but never keeps sending events.
final class MqttBridge: MqttStepping {
    #if TELAVIVA_CORE
    private let handle: OpaquePointer?
    #endif
    private let lock = NSLock()
    private var faulted = false

    /// True after a failed call. Every later call returns nil.
    var isFaulted: Bool {
        lock.lock(); defer { lock.unlock() }
        return faulted
    }

    init() {
        #if TELAVIVA_CORE
        var created: OpaquePointer?
        let status = tv_mqtt_create(TV_CORE_ABI_VERSION, &created)
        handle = status == TV_OK ? created : nil
        #endif
    }

    deinit {
        #if TELAVIVA_CORE
        if let handle { tv_mqtt_destroy(handle) }
        #endif
    }

    /// Runs one event. Calls are serialized, so the core never sees two at once.
    func step(_ event: [String: Any]) -> MqttResult? {
        lock.lock(); defer { lock.unlock() }
        guard !faulted else { return nil }
        guard let result = performStep(event) else {
            faulted = true
            return nil
        }
        return result
    }

    /// Runs one receive. `nowMs` is clamped to zero when negative.
    func receive(connection: UInt64, nowMs: Int, data: Data) -> MqttResult? {
        lock.lock(); defer { lock.unlock() }
        guard !faulted else { return nil }
        guard let result = performReceive(connection: connection, nowMs: nowMs, data: data) else {
            faulted = true
            return nil
        }
        return result
    }

    /// Encodes one event, runs `tv_mqtt_step` and decodes the reply. Returns nil on any failure.
    private func performStep(_ event: [String: Any]) -> MqttResult? {
        #if TELAVIVA_CORE
        guard let handle, JSONSerialization.isValidJSONObject(event),
              let bytes = try? JSONSerialization.data(withJSONObject: event) else { return nil }
        var buffer = TvBuffer(data: nil, len: 0)
        defer { tv_buffer_free(&buffer) }
        let status = bytes.withUnsafeBytes { raw in
            tv_mqtt_step(handle, raw.baseAddress?.assumingMemoryBound(to: UInt8.self), raw.count, &buffer)
        }
        guard status == TV_OK, let data = buffer.data else { return nil }
        return MqttResult.decode(Data(bytes: data, count: buffer.len))
        #else
        return nil
        #endif
    }

    /// Runs `tv_mqtt_receive` on the bytes of one connection and decodes the reply. Returns nil on any failure.
    private func performReceive(connection: UInt64, nowMs: Int, data: Data) -> MqttResult? {
        #if TELAVIVA_CORE
        guard let handle else { return nil }
        var buffer = TvBuffer(data: nil, len: 0)
        defer { tv_buffer_free(&buffer) }
        let status = data.withUnsafeBytes { raw in
            tv_mqtt_receive(handle, connection, UInt64(max(0, nowMs)),
                            raw.baseAddress?.assumingMemoryBound(to: UInt8.self), raw.count, &buffer)
        }
        guard status == TV_OK, let bytes = buffer.data else { return nil }
        return MqttResult.decode(Data(bytes: bytes, count: buffer.len))
        #else
        return nil
        #endif
    }

    /// Decodes a hex string of even length, in either case. Returns nil for any other text.
    static func data(hex: String) -> Data? {
        let digits = Array(hex.utf8)
        guard digits.count % 2 == 0 else { return nil }
        var bytes: [UInt8] = []
        bytes.reserveCapacity(digits.count / 2)
        var index = 0
        while index < digits.count {
            guard let high = hexDigitValue(digits[index]), let low = hexDigitValue(digits[index + 1]) else {
                return nil
            }
            bytes.append((high << 4) | low)
            index += 2
        }
        return Data(bytes)
    }

    private static func hexDigitValue(_ digit: UInt8) -> UInt8? {
        switch digit {
        case 0x30...0x39: return digit - 0x30
        case 0x61...0x66: return digit - 0x61 + 10
        case 0x41...0x46: return digit - 0x41 + 10
        default: return nil
        }
    }
}

/// Wire form of a reply. `effects` is required; `next_deadline_ms` and `browse` may be null or absent.
private struct WireMqttResult: Decodable {
    let effects: [WireMqttEffect]
    let nextDeadline: Double?
    let browse: SensorBrowseResult?

    enum CodingKeys: String, CodingKey {
        case effects
        case nextDeadline = "next_deadline_ms"
        case browse
    }
}

/// One effect as it appears on the wire. The fields a type needs are checked when it is converted.
private struct WireMqttEffect: Decodable {
    let type: String
    let connection: UInt64?
    let host: String?
    let port: Int?
    let tls: Bool?
    let hex: String?
    let commandJSON: String?

    enum CodingKeys: String, CodingKey {
        case type, connection, host, port, tls, hex
        case commandJSON = "command_json"
    }

    /// Converts the wire effect. Returns nil for an unknown type or a missing field.
    func effect() -> MqttEffect? {
        switch type {
        case "open":
            guard let connection, let host, let port, let tls else { return nil }
            return .open(connection: connection, host: host, port: port, tls: tls)
        case "send":
            guard let connection, let hex, let data = MqttBridge.data(hex: hex) else { return nil }
            return .send(connection: connection, data: data)
        case "close":
            guard let connection else { return nil }
            return .close(connection: connection)
        case "submit_command":
            guard let commandJSON else { return nil }
            return .submitCommand(json: commandJSON)
        default:
            return nil
        }
    }
}
