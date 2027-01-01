import Foundation

/// One instruction from the Home Assistant core. The driver runs the effects of a reply in order.
enum HaEffect: Equatable {
    /// Opens a WebSocket to `url`: the normalized address with `ws` or `wss` and the API path.
    case open(connection: UInt64, url: String)
    /// Sends one text message on an open connection.
    case send(connection: UInt64, text: String)
    /// Closes a connection the core no longer needs.
    case close(connection: UInt64)
    /// Passes `json` (a `sensor_state` command) to `tv_submit`.
    case submitCommand(json: String)
}

/// The decoded reply of one Home Assistant step or receive.
struct HaResult: Equatable {
    var effects: [HaEffect] = []
    /// Monotonic milliseconds of the next `tick`, or nil when no timer is needed.
    var nextDeadline: Double?
    /// The entity list after `browse_list`; nil in every other reply.
    var browse: SensorBrowseResult?
    /// The normalized address after `normalize_url`: nil when the core refuses the text, and in every other reply.
    var url: String?

    /// Decodes one reply. Returns nil when the JSON is malformed or an effect is unknown or incomplete.
    static func decode(_ data: Data) -> HaResult? {
        guard let wire = try? JSONDecoder().decode(WireHaResult.self, from: data) else { return nil }
        var effects: [HaEffect] = []
        for item in wire.effects {
            guard let effect = item.effect() else { return nil }
            effects.append(effect)
        }
        return HaResult(effects: effects, nextDeadline: wire.nextDeadline, browse: wire.browse, url: wire.url)
    }
}

extension HaEffect {
    /// True for `close`, the only effect that still runs while the driver shuts down.
    var isClose: Bool {
        if case .close = self { return true }
        return false
    }
}

/// Anything that runs Home Assistant core steps. `HaBridge` is the production implementation.
protocol HaStepping: AnyObject {
    /// Applies one event (a JSON object with a `type` and `now_ms`) and returns the reply, or nil when the step failed.
    func step(_ event: [String: Any]) -> HaResult?
    /// Applies one complete WebSocket text message received on a connection and returns the reply, or nil when the
    /// step failed.
    func receive(connection: UInt64, nowMs: Int, data: Data) -> HaResult?
}

/// Owns the `TvHa` handle. Each call encodes its input, runs one core call and decodes the reply. A failed call
/// (a non-OK status, an undecodable reply or an event the core rejects) faults the bridge for good: every later call
/// returns nil without touching the handle, so a broken ABI stops the sensors but never keeps sending events.
final class HaBridge: HaStepping {
    /// The largest WebSocket message the core accepts, in bytes (16 MiB). The transport caps messages at this size too,
    /// and the driver closes a connection whose message is larger before it reaches the core.
    static let maximumMessageBytes = 16 * 1024 * 1024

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
        let status = tv_ha_create(TV_CORE_ABI_VERSION, &created)
        handle = status == TV_OK ? created : nil
        #endif
    }

    deinit {
        #if TELAVIVA_CORE
        if let handle { tv_ha_destroy(handle) }
        #endif
    }

    /// Normalizes an address as the core does, through a short-lived handle. Returns the normalized address, or nil when
    /// the core refuses the text. The Sensors page calls it before it saves an address.
    static func normalizedURL(_ text: String) -> String? {
        HaBridge().step(["type": "normalize_url", "now_ms": 0, "text": text])?.url
    }

    /// Runs one event. Calls are serialized, so the core never sees two at once.
    func step(_ event: [String: Any]) -> HaResult? {
        lock.lock(); defer { lock.unlock() }
        guard !faulted else { return nil }
        guard let result = performStep(event) else {
            faulted = true
            return nil
        }
        return result
    }

    /// Runs one receive. `nowMs` is clamped to zero when negative.
    func receive(connection: UInt64, nowMs: Int, data: Data) -> HaResult? {
        lock.lock(); defer { lock.unlock() }
        guard !faulted else { return nil }
        guard let result = performReceive(connection: connection, nowMs: nowMs, data: data) else {
            faulted = true
            return nil
        }
        return result
    }

    /// Encodes one event, runs `tv_ha_step` and decodes the reply. Returns nil on any failure.
    private func performStep(_ event: [String: Any]) -> HaResult? {
        #if TELAVIVA_CORE
        guard let handle, JSONSerialization.isValidJSONObject(event),
              let bytes = try? JSONSerialization.data(withJSONObject: event) else { return nil }
        var buffer = TvBuffer(data: nil, len: 0)
        defer { tv_buffer_free(&buffer) }
        let status = bytes.withUnsafeBytes { raw in
            tv_ha_step(handle, raw.baseAddress?.assumingMemoryBound(to: UInt8.self), raw.count, &buffer)
        }
        guard status == TV_OK, let data = buffer.data else { return nil }
        return HaResult.decode(Data(bytes: data, count: buffer.len))
        #else
        return nil
        #endif
    }

    /// Runs `tv_ha_receive` on one message and decodes the reply. An empty message goes to the core as a zero-length
    /// buffer, which the core refuses as a protocol error and closes the connection. Returns nil on any failure.
    private func performReceive(connection: UInt64, nowMs: Int, data: Data) -> HaResult? {
        #if TELAVIVA_CORE
        guard let handle else { return nil }
        var buffer = TvBuffer(data: nil, len: 0)
        defer { tv_buffer_free(&buffer) }
        let status = data.withUnsafeBytes { raw in
            tv_ha_receive(handle, connection, UInt64(max(0, nowMs)),
                          raw.baseAddress?.assumingMemoryBound(to: UInt8.self), raw.count, &buffer)
        }
        guard status == TV_OK, let bytes = buffer.data else { return nil }
        return HaResult.decode(Data(bytes: bytes, count: buffer.len))
        #else
        return nil
        #endif
    }
}

/// Wire form of a reply. `effects` is required; `next_deadline_ms`, `browse` and `url` may be null or absent.
private struct WireHaResult: Decodable {
    let effects: [WireHaEffect]
    let nextDeadline: Double?
    let browse: SensorBrowseResult?
    let url: String?

    enum CodingKeys: String, CodingKey {
        case effects, browse, url
        case nextDeadline = "next_deadline_ms"
    }
}

/// One effect as it appears on the wire. The fields a type needs are checked when it is converted.
private struct WireHaEffect: Decodable {
    let type: String
    let connection: UInt64?
    let url: String?
    let text: String?
    let commandJSON: String?

    enum CodingKeys: String, CodingKey {
        case type, connection, url, text
        case commandJSON = "command_json"
    }

    /// Converts the wire effect. Returns nil for an unknown type or a missing field.
    func effect() -> HaEffect? {
        switch type {
        case "open":
            guard let connection, let url else { return nil }
            return .open(connection: connection, url: url)
        case "send":
            guard let connection, let text else { return nil }
            return .send(connection: connection, text: text)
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
