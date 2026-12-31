import Foundation

// End-to-end test of the MQTT path: the real MqttBridge (the Rust core), the real MqttDriver and the real NWConnection
// transport, against tools/tests/mqtt-test-server.mjs on the loopback address. The arguments are the path of that script,
// then the PEM certificate and key the TLS scenario serves (tools/tests/test-mqtt-end-to-end.sh generates them for each
// run and never commits them). Every wait is bounded, so a stuck step fails instead of hanging CI. Passwords are random
// per run and are never printed.

/// How long any single wait may take, in seconds.
private let waitSeconds: TimeInterval = 20

/// The one sensor the test configures: a numeric value in a JSON field of one topic.
private let testTopic = "zigbee2mqtt/office"
private let testItem = SensorItem(id: "s-1f3a", name: "Office light", kind: .numeric, topic: testTopic,
                                  field: "/illuminance", availabilityTopic: "", present: nil, absent: nil)

/// The password the test server requires, and a different one for the wrong-password case.
private let serverPassword = UUID().uuidString
private let wrongPassword = UUID().uuidString

/// A step that failed. Its message is printed after `redacted`.
private struct StepFailure: Error {
    let step: String
    let message: String
}

/// Replaces both passwords in text, so no message can print one, even when the server echoes it.
private func redacted(_ text: String) -> String {
    text.replacingOccurrences(of: serverPassword, with: "<redacted>")
        .replacingOccurrences(of: wrongPassword, with: "<redacted>")
}

/// The `sensor_state` commands the driver submitted, in order. The driver calls `record` on its own queue.
private final class StateLog {
    private let lock = NSLock()
    private var stored: [[String: Any]] = []

    /// Keeps the command when it is a `sensor_state`. The other commands, such as sensor ticks, are not part of the test.
    func record(_ json: String) {
        guard let data = json.data(using: .utf8),
              let object = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
              (object["type"] as? String) == "sensor_state" else { return }
        lock.lock(); defer { lock.unlock() }
        stored.append(object)
    }

    var states: [[String: Any]] {
        lock.lock(); defer { lock.unlock() }
        return stored
    }
}

/// The status and value of the first sensor of a state. Both are nil when the state lists no sensor.
private func firstSensor(of state: [String: Any]) -> (status: String?, value: Double?) {
    guard let values = state["values"] as? [[String: Any]], let first = values.first else { return (nil, nil) }
    return (first["status"] as? String, first["value"] as? Double)
}

/// True for a state of the connected session that reports `value` as ok.
private func isConnected(_ state: [String: Any], reporting value: Double) -> Bool {
    let sensor = firstSensor(of: state)
    return (state["connection"] as? String) == "connected" && sensor.status == "ok" && sensor.value == value
}

/// A short summary of the last state, for a failure message.
private func describeLastState(_ log: StateLog) -> String {
    guard let last = log.states.last else { return "no sensor_state was submitted" }
    let sensor = firstSensor(of: last)
    let connection = (last["connection"] as? String) ?? "none"
    let error = (last["error"] as? String) ?? "none"
    return "last state: connection \(connection), error \(error), status \(sensor.status ?? "none")"
}

/// Pumps the main run loop until `condition` holds or `seconds` pass. Returns whether it held.
private func waitUntil(seconds: TimeInterval = waitSeconds, _ condition: () -> Bool) -> Bool {
    let deadline = Date(timeIntervalSinceNow: seconds)
    while !condition() {
        if Date() >= deadline { return false }
        _ = RunLoop.main.run(mode: .default, before: Date(timeIntervalSinceNow: 0.05))
    }
    return true
}

/// Waits until a state at or after `start` matches. Returns its index, or nil when none matches in time.
private func waitForState(_ log: StateLog, from start: Int, seconds: TimeInterval = waitSeconds,
                          _ matches: ([String: Any]) -> Bool) -> Int? {
    let deadline = Date(timeIntervalSinceNow: seconds)
    while true {
        let states = log.states
        var index = start
        while index < states.count {
            if matches(states[index]) { return index }
            index += 1
        }
        if Date() >= deadline { return nil }
        _ = RunLoop.main.run(mode: .default, before: Date(timeIntervalSinceNow: 0.05))
    }
}

/// One `mqtt-test-server.mjs` process. Commands go to its stdin; its stdout and stderr are drained in the background.
private final class TestServer {
    private let process = Process()
    private let input = Pipe()
    private let output = Pipe()
    private let errors = Pipe()
    private let lock = NSLock()
    private var outputBytes = Data()
    private var errorBytes = Data()

    init(script: String, arguments: [String]) {
        process.executableURL = URL(fileURLWithPath: "/usr/bin/env")
        process.arguments = ["node", script] + arguments
        process.standardInput = input
        process.standardOutput = output
        process.standardError = errors
        output.fileHandleForReading.readabilityHandler = { [weak self] handle in
            let chunk = handle.availableData
            if chunk.isEmpty {
                handle.readabilityHandler = nil
            } else {
                self?.appendOutput(chunk)
            }
        }
        errors.fileHandleForReading.readabilityHandler = { [weak self] handle in
            let chunk = handle.availableData
            if chunk.isEmpty {
                handle.readabilityHandler = nil
            } else {
                self?.appendErrors(chunk)
            }
        }
    }

    /// Launches the server and waits for its "listening <port>" line. Returns the port.
    func start() throws -> Int {
        try process.run()
        guard waitUntil({ listeningPort() != nil || !process.isRunning }) else {
            throw StepFailure(step: "start server", message: "no listening line within 20 s")
        }
        guard let port = listeningPort() else {
            throw StepFailure(step: "start server",
                              message: "the server exited with status \(process.terminationStatus)\(errorSummary())")
        }
        return port
    }

    /// Writes one command line to the server's stdin. A server that already exited fails the write; its exit status
    /// reports the outcome.
    func send(_ command: [String: Any]) {
        guard var line = try? JSONSerialization.data(withJSONObject: command) else { return }
        line.append(0x0A)
        _ = try? input.fileHandleForWriting.write(contentsOf: line)
    }

    /// Publishes a payload on the test topic.
    func publish(_ payload: String) {
        send(["cmd": "publish", "topic": testTopic, "payload": payload])
    }

    /// Asks the server to quit and returns its exit status, or nil when it did not exit in time.
    func quit() -> Int32? {
        send(["cmd": "quit"])
        guard waitUntil({ !process.isRunning }) else { return nil }
        return process.terminationStatus
    }

    /// The last bytes the server wrote to stderr, for a failure message. Empty when there are none.
    func errorSummary() -> String {
        lock.lock(); defer { lock.unlock() }
        let text = String(decoding: errorBytes.suffix(300), as: UTF8.self)
            .trimmingCharacters(in: .whitespacesAndNewlines)
        return text.isEmpty ? "" : " (server: \(text))"
    }

    /// Stops the server if it still runs. Every test path calls it, so a failed step leaves no server behind.
    func terminate() {
        if process.isRunning { process.terminate() }
    }

    /// The port of the first stdout line, once that line is complete. Nil before then.
    private func listeningPort() -> Int? {
        lock.lock(); defer { lock.unlock() }
        guard let newline = outputBytes.firstIndex(of: 0x0A) else { return nil }
        let line = String(decoding: outputBytes[outputBytes.startIndex..<newline], as: UTF8.self)
        let prefix = "listening "
        guard line.hasPrefix(prefix) else { return nil }
        return Int(line.dropFirst(prefix.count))
    }

    /// True when the server logged a CONNECT. The server logs one only after it reads a CONNECT packet, so a TLS handshake
    /// that fails before any packet leaves no such line.
    func loggedConnect() -> Bool {
        lock.lock(); defer { lock.unlock() }
        let text = String(decoding: outputBytes, as: UTF8.self)
        return text.split(separator: "\n").contains { $0.hasPrefix("connect ") }
    }

    private func appendOutput(_ chunk: Data) {
        lock.lock(); defer { lock.unlock() }
        outputBytes.append(chunk)
    }

    private func appendErrors(_ chunk: Data) {
        lock.lock(); defer { lock.unlock() }
        errorBytes.append(chunk)
    }
}

/// The production driver: the real core handle and the NWConnection transport. Submitted commands go to `log`.
private func makeDriver(_ log: StateLog) -> MqttDriver {
    MqttDriver(submit: { log.record($0) })
}

/// Publishes `value` until a connected state reports it. A publish that reaches the server before the driver's
/// SUBSCRIBE is not delivered, so each try publishes again. The value itself must still arrive within 20 s.
private func publishUntilReported(_ value: Int, server: TestServer, log: StateLog, from start: Int,
                                  step: String) throws {
    let deadline = Date(timeIntervalSinceNow: waitSeconds)
    while Date() < deadline {
        server.publish("{\"illuminance\":\(value)}")
        let found = waitForState(log, from: start, seconds: 1) { isConnected($0, reporting: Double(value)) }
        if found != nil { return }
    }
    throw StepFailure(step: step, message: "no connected state reported \(value) within 20 s; \(describeLastState(log))")
}

/// Stops the driver, then asks the server to quit. A status of 0 proves the client never published: the server exits
/// with 1 on any PUBLISH from a client.
private func shutDownAndQuit(driver: MqttDriver, server: TestServer, step: String) throws {
    driver.shutdown()
    driver.flush()
    guard let status = server.quit() else {
        throw StepFailure(step: step, message: "the server did not exit within 20 s")
    }
    guard status == 0 else {
        throw StepFailure(step: step,
                          message: "the server exited with status \(status), so a client published\(server.errorSummary())")
    }
    print("ok: \(step): the server exited with 0, so the client never published")
}

/// Connects and receives a value, reconnects after the server drops the connection, receives a second value, and
/// quits the server.
private func connectReceiveReconnectAndQuit(script: String) throws {
    let log = StateLog()
    let server = TestServer(script: script, arguments: ["--host", "127.0.0.1", "--port", "0"])
    defer { server.terminate() }
    let port = try server.start()
    let driver = makeDriver(log)
    driver.configure(server: SensorServer(enabled: true, host: "127.0.0.1", port: port, username: "", tls: false),
                     password: "", items: [testItem])

    try publishUntilReported(142, server: server, log: log, from: 0, step: "connect and receive")
    print("ok: connect and receive: 142 reported while connected")

    let dropIndex = log.states.count
    server.send(["cmd": "drop"])
    guard let lost = waitForState(log, from: dropIndex, { ($0["connection"] as? String) != "connected" }) else {
        throw StepFailure(step: "drop and reconnect",
                          message: "the driver did not report the lost connection; \(describeLastState(log))")
    }
    guard let back = waitForState(log, from: lost + 1, { ($0["connection"] as? String) == "connected" }) else {
        throw StepFailure(step: "drop and reconnect",
                          message: "the driver did not reconnect within 20 s; \(describeLastState(log))")
    }
    print("ok: drop and reconnect: the driver reconnected")

    try publishUntilReported(150, server: server, log: log, from: back, step: "receive after reconnect")
    print("ok: receive after reconnect: 150 reported")

    try shutDownAndQuit(driver: driver, server: server, step: "quit after reconnect")
}

/// A wrong password is reported as the `auth` error, and the server still never receives a PUBLISH.
private func wrongPasswordIsAuthError(script: String) throws {
    let log = StateLog()
    let server = TestServer(script: script,
                            arguments: ["--host", "127.0.0.1", "--port", "0",
                                        "--username", "telaviva", "--password", serverPassword])
    defer { server.terminate() }
    let port = try server.start()
    let driver = makeDriver(log)
    driver.configure(server: SensorServer(enabled: true, host: "127.0.0.1", port: port, username: "telaviva", tls: false),
                     password: wrongPassword, items: [testItem])

    guard waitForState(log, from: 0, { ($0["error"] as? String) == "auth" }) != nil else {
        throw StepFailure(step: "wrong password", message: "no auth error within 20 s; \(describeLastState(log))")
    }
    print("ok: wrong password: the state reports auth")

    try shutDownAndQuit(driver: driver, server: server, step: "quit after auth error")
}

/// True for a connected state whose first sensor is invalid and has no value: the core's report of a message that is not
/// a number.
private func isInvalid(_ state: [String: Any]) -> Bool {
    let sensor = firstSensor(of: state)
    return (state["connection"] as? String) == "connected" && sensor.status == "invalid" && sensor.value == nil
}

/// A text that is not a number, published to the numeric topic, is reported as invalid with no value. A number published
/// after it is then reported as ok.
private func unreadableTextThenNumber(script: String) throws {
    let log = StateLog()
    let server = TestServer(script: script, arguments: ["--host", "127.0.0.1", "--port", "0"])
    defer { server.terminate() }
    let port = try server.start()
    let driver = makeDriver(log)
    driver.configure(server: SensorServer(enabled: true, host: "127.0.0.1", port: port, username: "", tls: false),
                     password: "", items: [testItem])

    // A publish that reaches the server before the driver's SUBSCRIBE is not delivered, so each try publishes again.
    let deadline = Date(timeIntervalSinceNow: waitSeconds)
    var invalidIndex: Int? = nil
    while invalidIndex == nil && Date() < deadline {
        server.publish("not a number")
        invalidIndex = waitForState(log, from: 0, seconds: 1) { isInvalid($0) }
    }
    guard let invalid = invalidIndex else {
        throw StepFailure(step: "unreadable text", message: "no invalid state within 20 s; \(describeLastState(log))")
    }
    print("ok: unreadable text: the state reports invalid with no value")

    try publishUntilReported(77, server: server, log: log, from: invalid + 1, step: "number after unreadable text")
    print("ok: number after unreadable text: 77 reported")

    try shutDownAndQuit(driver: driver, server: server, step: "quit after unreadable text")
}

/// A server whose certificate is self-signed is refused. The state reports tls_untrusted and no other error, the connection
/// never comes up, and the server never reads a CONNECT packet. The server is TLS-only, so a retry without TLS could not
/// reach CONNECT either; a retry that sent plain text would fail differently and show up as another error.
private func tlsUntrustedIsReportedWithoutConnecting(script: String, certificate: String, key: String) throws {
    let log = StateLog()
    let server = TestServer(script: script,
                            arguments: ["--host", "127.0.0.1", "--port", "0", "--tls-cert", certificate, "--tls-key", key])
    defer { server.terminate() }
    let port = try server.start()
    let driver = makeDriver(log)
    driver.configure(server: SensorServer(enabled: true, host: "127.0.0.1", port: port, username: "", tls: true),
                     password: "", items: [testItem])

    guard waitForState(log, from: 0, { ($0["error"] as? String) == "tls_untrusted" }) != nil else {
        throw StepFailure(step: "untrusted certificate",
                          message: "no tls_untrusted error within 20 s; \(describeLastState(log))")
    }
    print("ok: untrusted certificate: the state reports tls_untrusted")

    // Let any retry run for a few seconds, then check what it produced.
    _ = waitUntil(seconds: 3) { false }
    let errors = Set(log.states.compactMap { $0["error"] as? String })
    guard errors == ["tls_untrusted"] else {
        throw StepFailure(step: "untrusted certificate",
                          message: "the errors were \(errors.sorted()) instead of only tls_untrusted")
    }
    guard !log.states.contains(where: { ($0["connection"] as? String) == "connected" }) else {
        throw StepFailure(step: "untrusted certificate", message: "the connection was reported as connected")
    }
    guard !server.loggedConnect() else {
        throw StepFailure(step: "untrusted certificate", message: "the server received a CONNECT packet")
    }
    print("ok: untrusted certificate: no CONNECT reached the server and the connection never came up")

    try shutDownAndQuit(driver: driver, server: server, step: "quit after untrusted certificate")
}

@main
private struct MqttEndToEndTests {
    static func main() {
        // A write to a server that already exited must fail as an error, not end the test with SIGPIPE.
        _ = signal(SIGPIPE, SIG_IGN)
        guard CommandLine.arguments.count == 4 else {
            report("usage: mqtt-end-to-end-tests <path to mqtt-test-server.mjs> <tls certificate> <tls key>")
            exit(2)
        }
        let script = CommandLine.arguments[1]
        let certificate = CommandLine.arguments[2]
        let key = CommandLine.arguments[3]
        do {
            try connectReceiveReconnectAndQuit(script: script)
            try wrongPasswordIsAuthError(script: script)
            try unreadableTextThenNumber(script: script)
            try tlsUntrustedIsReportedWithoutConnecting(script: script, certificate: certificate, key: key)
        } catch let failure as StepFailure {
            report("MQTT end-to-end test failed at step \"\(failure.step)\": \(failure.message)")
            exit(1)
        } catch {
            report("MQTT end-to-end test failed: \(error)")
            exit(1)
        }
        print("MQTT end-to-end tests passed")
    }

    private static func report(_ text: String) {
        _ = try? FileHandle.standardError.write(contentsOf: Data(redacted(text + "\n").utf8))
    }
}
