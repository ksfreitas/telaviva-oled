import Foundation

// End-to-end test of the Home Assistant path: the real HaBridge (the Rust core), the real HaDriver and the real NWConnection
// transport, against tools/tests/ha-test-server.mjs on the loopback address. The arguments are the path of that script,
// then the PEM certificate and key the TLS scenario serves (tools/tests/test-ha-end-to-end.sh generates them for each run
// and never commits them). Every wait is bounded, so a stuck step fails instead of hanging CI. The access tokens are random
// per run and are never printed.

/// How long any single wait may take, in seconds.
private let waitSeconds: TimeInterval = 20

/// The one sensor the test configures: the numeric entity that the test server starts at 142 lx.
private let testEntityID = "sensor.office_illuminance"
private let testItem = SensorItem(id: "s-1f3a", name: "Office illuminance", kind: .numeric, entityID: testEntityID)

/// The access token the test server accepts, and a different one for the wrong-token case.
private let serverToken = UUID().uuidString
private let wrongToken = UUID().uuidString

/// How long the link may take to drop after the server stops answering. The keep-alive waits 30 s of silence and then
/// 10 s for a pong (FR-008: within 40 s); 45 s leaves a margin.
private let maximumDropSeconds: TimeInterval = 45
/// How long the stalled scenario waits for the drop and for the reconnect, in seconds.
private let stalledWaitSeconds: TimeInterval = 60

/// The message types a read-only session may send. Anything else, such as a service call, fails the test.
private let readOnlyMessageTypes: Set<String> = ["auth", "subscribe_entities", "get_states", "ping"]

/// A step that failed. Its message is printed after `redacted`.
private struct StepFailure: Error {
    let step: String
    let message: String
}

/// Replaces both tokens in text, so no message can print one, even when the server echoes it.
private func redacted(_ text: String) -> String {
    text.replacingOccurrences(of: serverToken, with: "<redacted>")
        .replacingOccurrences(of: wrongToken, with: "<redacted>")
}

/// The commands the driver submitted, in order. The driver calls `record` on its own queue.
private final class StateLog {
    private let lock = NSLock()
    private var stored: [[String: Any]] = []
    private var rawCommands: [String] = []

    /// Keeps every command as the text the driver passed on, for the leak check. A `sensor_state` is also kept as an object.
    func record(_ json: String) {
        lock.lock()
        rawCommands.append(json)
        lock.unlock()
        guard let data = json.data(using: .utf8),
              let object = (try? JSONSerialization.jsonObject(with: data)) as? [String: Any],
              (object["type"] as? String) == "sensor_state" else { return }
        lock.lock(); defer { lock.unlock() }
        stored.append(object)
    }

    /// The `sensor_state` commands, in order.
    var states: [[String: Any]] {
        lock.lock(); defer { lock.unlock() }
        return stored
    }

    /// Every command the driver submitted, in order, as the JSON text it passed on.
    var submitted: [String] {
        lock.lock(); defer { lock.unlock() }
        return rawCommands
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

/// Waits until a connected state reports `value`. Returns the index of that state.
private func waitForReported(_ value: Double, log: StateLog, from start: Int, step: String) throws -> Int {
    guard let index = waitForState(log, from: start, { isConnected($0, reporting: value) }) else {
        throw StepFailure(step: step, message: "no connected state reported \(value) within 20 s; \(describeLastState(log))")
    }
    return index
}

/// Waits until a connected state has the first sensor at `status`. Returns the index of that state.
private func waitForStatus(_ status: String, log: StateLog, from start: Int, step: String) throws -> Int {
    guard let index = waitForState(log, from: start, { state in
        (state["connection"] as? String) == "connected" && firstSensor(of: state).status == status
    }) else {
        throw StepFailure(step: step, message: "no connected state had status \(status) within 20 s; \(describeLastState(log))")
    }
    return index
}

/// One `ha-test-server.mjs` process. Commands go to its stdin; its stdout and stderr are drained in the background.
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

    /// Sets the state of the test entity. The server sends the change to every subscription that covers it.
    func setState(_ state: String) {
        send(["cmd": "set", "entity_id": testEntityID, "state": state, "attributes": ["unit_of_measurement": "lx"]])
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

    /// The last `report` answer the server printed, decoded, or nil when there is none.
    func lastReport() -> [String: Any]? {
        lock.lock(); defer { lock.unlock() }
        let text = String(decoding: outputBytes, as: UTF8.self)
        guard let line = text.split(separator: "\n").last(where: { $0.hasPrefix("report ") }) else { return nil }
        return (try? JSONSerialization.jsonObject(with: Data(line.dropFirst("report ".count).utf8))) as? [String: Any]
    }

    /// How many lines of the server's output start with `prefix`, such as "connect " or "auth invalid".
    func countLines(starting prefix: String) -> Int {
        lock.lock(); defer { lock.unlock() }
        let text = String(decoding: outputBytes, as: UTF8.self)
        return text.split(separator: "\n").filter { $0.hasPrefix(prefix) }.count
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
private func makeDriver(_ log: StateLog) -> HaDriver {
    HaDriver(submit: { log.record($0) })
}

/// Stops the driver, then asks the server to quit. The server exits with 0 when it quits normally.
private func shutDownAndQuit(driver: HaDriver, server: TestServer, step: String) throws {
    driver.shutdown()
    driver.flush()
    guard let status = server.quit() else {
        throw StepFailure(step: step, message: "the server did not exit within 20 s")
    }
    guard status == 0 else {
        throw StepFailure(step: step, message: "the server exited with status \(status)\(server.errorSummary())")
    }
    print("ok: \(step): the server exited with 0")
}

/// Asks the browse session for its list, and waits for the answer on the main queue. Nil when the session has none.
private func browseOnce(_ driver: HaDriver) -> SensorBrowseResult? {
    var answer: SensorBrowseResult?
    var answered = false
    driver.browseList { list in
        answer = list
        answered = true
    }
    _ = waitUntil(seconds: 5) { answered }
    return answer
}

/// Asks the browse session for its list until `matches` holds, or the wait runs out. Returns the list that matched.
private func waitForBrowse(_ driver: HaDriver, _ matches: (SensorBrowseResult) -> Bool) -> SensorBrowseResult? {
    let deadline = Date(timeIntervalSinceNow: waitSeconds)
    while Date() < deadline {
        if let list = browseOnce(driver), matches(list) { return list }
        _ = RunLoop.main.run(mode: .default, before: Date(timeIntervalSinceNow: 0.2))
    }
    return nil
}

/// Asks the server for its report and waits for the answer. Returns the counts by message type and the bad IDs.
private func requestReport(_ server: TestServer, step: String) throws -> (types: [String: Int], badIDs: Int) {
    let before = server.countLines(starting: "report ")
    server.send(["cmd": "report", "reset": false])
    guard waitUntil({ server.countLines(starting: "report ") > before }) else {
        throw StepFailure(step: step, message: "the server did not answer the report within 20 s")
    }
    guard let report = server.lastReport(), let types = report["types"] as? [String: Int],
          let badIDs = report["bad_ids"] as? Int else {
        throw StepFailure(step: step, message: "the report did not decode")
    }
    return (types, badIDs)
}

/// Connects and receives the entity's value, follows a change of it, reconnects after the server drops the connection,
/// and quits the server.
private func connectReceiveFollowAndReconnect(script: String) throws {
    let log = StateLog()
    let server = TestServer(script: script, arguments: ["--host", "127.0.0.1", "--port", "0", "--token", serverToken])
    defer { server.terminate() }
    let port = try server.start()
    let driver = makeDriver(log)
    driver.configure(server: SensorServer(enabled: true, url: "http://127.0.0.1:\(port)"), token: serverToken,
                     items: [testItem])

    _ = try waitForReported(142, log: log, from: 0, step: "connect and receive")
    print("ok: connect and receive: 142 reported while connected")

    server.setState("150")
    _ = try waitForReported(150, log: log, from: 0, step: "follow a change")
    print("ok: follow a change: 150 reported")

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
    // The first value after a reconnect is the subscription's initial state, so it proves the subscription is back.
    _ = try waitForReported(150, log: log, from: back, step: "drop and reconnect")
    print("ok: drop and reconnect: the driver reconnected and the subscription delivers again")

    server.setState("160")
    _ = try waitForReported(160, log: log, from: back, step: "follow after reconnect")
    print("ok: follow after reconnect: 160 reported")

    try shutDownAndQuit(driver: driver, server: server, step: "quit after reconnect")
}

/// A wrong token is reported as the `auth` error, and the client does not retry it: the server sees one connection.
private func wrongTokenIsAuthError(script: String) throws {
    let log = StateLog()
    let server = TestServer(script: script, arguments: ["--host", "127.0.0.1", "--port", "0", "--token", serverToken])
    defer { server.terminate() }
    let port = try server.start()
    let driver = makeDriver(log)
    driver.configure(server: SensorServer(enabled: true, url: "http://127.0.0.1:\(port)"), token: wrongToken,
                     items: [testItem])

    guard waitForState(log, from: 0, { ($0["error"] as? String) == "auth" }) != nil else {
        throw StepFailure(step: "wrong token", message: "no auth error within 20 s; \(describeLastState(log))")
    }
    print("ok: wrong token: the state reports auth")

    // Let any retry run for a few seconds, then check what it produced.
    _ = waitUntil(seconds: 3) { false }
    guard server.countLines(starting: "auth invalid") == 1, server.countLines(starting: "connect ") == 1 else {
        throw StepFailure(step: "wrong token", message: "the client retried after the refused token")
    }
    print("ok: wrong token: one connection and one refused token, with no retry")

    try shutDownAndQuit(driver: driver, server: server, step: "quit after auth error")
}

/// An entity that is unavailable is reported as offline, and it comes back when the entity does.
private func unavailableEntityIsOffline(script: String) throws {
    let log = StateLog()
    let server = TestServer(script: script, arguments: ["--host", "127.0.0.1", "--port", "0", "--token", serverToken])
    defer { server.terminate() }
    let port = try server.start()
    let driver = makeDriver(log)
    driver.configure(server: SensorServer(enabled: true, url: "http://127.0.0.1:\(port)"), token: serverToken,
                     items: [testItem])
    _ = try waitForReported(142, log: log, from: 0, step: "unavailable entity")

    server.setState("unavailable")
    _ = try waitForStatus("offline", log: log, from: 0, step: "unavailable entity")
    print("ok: unavailable entity: the state reports offline")

    server.setState("165")
    _ = try waitForReported(165, log: log, from: 0, step: "entity back after unavailable")
    print("ok: entity back after unavailable: 165 reported")

    try shutDownAndQuit(driver: driver, server: server, step: "quit after unavailable entity")
}

/// The browse session lists the server's entities, the test sensor among them as a number, and the client sends only
/// read requests during it.
private func browseListsEntitiesReadOnly(script: String) throws {
    let log = StateLog()
    let server = TestServer(script: script, arguments: ["--host", "127.0.0.1", "--port", "0", "--token", serverToken])
    defer { server.terminate() }
    let port = try server.start()
    let driver = makeDriver(log)
    driver.browseStart(server: SensorServer(enabled: true, url: "http://127.0.0.1:\(port)"), token: serverToken)

    guard let listed = waitForBrowse(driver, { list in
        list.state == "connected" && list.entities.contains { $0.entityID == testEntityID }
    }) else {
        throw StepFailure(step: "browse", message: "the list did not include the test sensor within 20 s")
    }
    guard let entity = listed.entities.first(where: { $0.entityID == testEntityID }),
          entity.kind == .numeric, entity.unit == "lx" else {
        throw StepFailure(step: "browse", message: "the test sensor is not listed as a numeric sensor in lx")
    }
    print("ok: browse: the list has the test sensor as a number")

    let report = try requestReport(server, step: "browse")
    guard report.badIDs == 0, Set(report.types.keys).isSubset(of: readOnlyMessageTypes) else {
        throw StepFailure(step: "browse",
                          message: "the client sent \(report.types.keys.sorted()) with \(report.badIDs) bad message IDs")
    }
    print("ok: browse: the client sent only read requests, with no bad message IDs")

    driver.browseStop()
    try shutDownAndQuit(driver: driver, server: server, step: "quit after browse")
}

/// A server whose certificate is self-signed is refused. The state reports tls_untrusted and no other error, the connection
/// never comes up, and the server never reads a WebSocket upgrade. The server is TLS-only, so a retry without TLS could not
/// reach the upgrade either.
private func tlsUntrustedIsReportedWithoutConnecting(script: String, certificate: String, key: String) throws {
    let log = StateLog()
    let server = TestServer(script: script,
                            arguments: ["--host", "127.0.0.1", "--port", "0", "--token", serverToken,
                                        "--tls-cert", certificate, "--tls-key", key])
    defer { server.terminate() }
    let port = try server.start()
    let driver = makeDriver(log)
    driver.configure(server: SensorServer(enabled: true, url: "https://127.0.0.1:\(port)"), token: serverToken,
                     items: [testItem])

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
    guard server.countLines(starting: "connect ") == 0 else {
        throw StepFailure(step: "untrusted certificate", message: "the server received a WebSocket upgrade")
    }
    print("ok: untrusted certificate: no upgrade reached the server and the connection never came up")

    try shutDownAndQuit(driver: driver, server: server, step: "quit after untrusted certificate")
}

/// Asks a server to quit and checks that it exits with 0.
private func quitServer(_ server: TestServer, step: String) throws {
    guard let status = server.quit() else {
        throw StepFailure(step: step, message: "the server did not exit within 20 s")
    }
    guard status == 0 else {
        throw StepFailure(step: step, message: "the server exited with status \(status)\(server.errorSummary())")
    }
}

/// A server that stops answering drops the link within the bound of FR-008, and the link returns after the server resumes.
private func stalledServerDropsTheLinkAndRecovers(script: String) throws {
    let log = StateLog()
    let server = TestServer(script: script, arguments: ["--host", "127.0.0.1", "--port", "0", "--token", serverToken])
    defer { server.terminate() }
    let port = try server.start()
    let driver = makeDriver(log)
    driver.configure(server: SensorServer(enabled: true, url: "http://127.0.0.1:\(port)"), token: serverToken,
                     items: [testItem])
    _ = try waitForReported(142, log: log, from: 0, step: "stalled server")

    // The server reads and answers nothing. The keep-alive (30 s of silence) and its pong wait (10 s) drop the link.
    let dropFrom = log.states.count
    let stalledAt = Date()
    server.send(["cmd": "stall"])
    guard let lost = waitForState(log, from: dropFrom, seconds: stalledWaitSeconds,
                                  { ($0["connection"] as? String) != "connected" }) else {
        throw StepFailure(step: "stalled server",
                          message: "the link was not dropped within 60 s; \(describeLastState(log))")
    }
    let dropSeconds = Date().timeIntervalSince(stalledAt)
    guard dropSeconds <= maximumDropSeconds else {
        throw StepFailure(step: "stalled server",
                          message: "the link dropped \(String(format: "%.1f", dropSeconds)) s after the stall, over the 45 s bound")
    }
    guard (log.states[lost]["error"] as? String) == "closed" else {
        throw StepFailure(step: "stalled server",
                          message: "the drop was not reported as closed; \(describeLastState(log))")
    }
    print("ok: stalled server: the link dropped \(String(format: "%.1f", dropSeconds)) s after the stall")

    let resumeFrom = log.states.count
    server.send(["cmd": "resume"])
    server.setState("160")
    guard let back = waitForState(log, from: resumeFrom, seconds: stalledWaitSeconds,
                                  { ($0["connection"] as? String) == "connected" }) else {
        throw StepFailure(step: "stalled server",
                          message: "the driver did not reconnect within 60 s; \(describeLastState(log))")
    }
    _ = try waitForReported(160, log: log, from: back, step: "stalled server")
    print("ok: stalled server: the driver reconnected after resume and reports 160")

    try shutDownAndQuit(driver: driver, server: server, step: "quit after stalled server")
}

/// The token, the address, the entity ID and the sensor name never reach a submitted command, and a refused token is refused
/// without the right one leaking. The macOS driver keeps no diagnostics of its own, so the check covers every command the
/// driver submits and names the kind of value that leaks, never the value.
private func secretsStayOutOfSubmittedCommands(script: String) throws {
    let log = StateLog()
    let server = TestServer(script: script, arguments: ["--host", "127.0.0.1", "--port", "0", "--token", serverToken])
    defer { server.terminate() }
    let port = try server.start()
    let address = "http://127.0.0.1:\(port)"
    let driver = makeDriver(log)
    // A wrong token first, then the right one: the new configuration retries at once.
    driver.configure(server: SensorServer(enabled: true, url: address), token: wrongToken, items: [testItem])
    guard waitForState(log, from: 0, { ($0["error"] as? String) == "auth" }) != nil else {
        throw StepFailure(step: "secrets", message: "no auth error within 20 s; \(describeLastState(log))")
    }
    driver.configure(server: SensorServer(enabled: true, url: address), token: serverToken, items: [testItem])
    _ = try waitForReported(142, log: log, from: 0, step: "secrets")
    server.setState("143")
    _ = try waitForReported(143, log: log, from: 0, step: "secrets")

    // The Add sensor sheet opens a browse with the wrong token, which the server refuses.
    driver.browseStart(server: SensorServer(enabled: true, url: address), token: wrongToken)
    let refusedList = waitForBrowse(driver) { $0.error == "auth" }
    driver.browseStop()
    guard refusedList != nil else {
        throw StepFailure(step: "secrets", message: "the browse with the wrong token was not refused within 20 s")
    }
    try shutDownAndQuit(driver: driver, server: server, step: "quit after secrets")

    let leaks = leakedSecretKinds(in: log.submitted)
    guard leaks.isEmpty else {
        throw StepFailure(step: "secrets", message: "the submitted commands hold \(leaks.joined(separator: ", "))")
    }
    print("ok: secrets: \(log.submitted.count) submitted commands hold no token, address, entity ID or sensor name")
}

/// The kinds of secret that any submitted command holds. Only the kinds are named.
private func leakedSecretKinds(in commands: [String]) -> [String] {
    let secrets: [(kind: String, value: String)] = [
        (kind: "the token", value: serverToken),
        (kind: "the wrong token", value: wrongToken),
        (kind: "the address", value: "127.0.0.1"),
        (kind: "an entity ID", value: testEntityID),
        (kind: "a sensor name", value: testItem.name)
    ]
    var found: [String] = []
    for secret in secrets where commands.contains(where: { $0.contains(secret.value) }) {
        found.append(secret.kind)
    }
    return found
}

/// The server answers every WebSocket upgrade with a 302 to a second server. The redirect is not followed: the target gets no
/// connection and no message, so no token reaches it, and the client never reports a connection.
private func redirectIsNotFollowed(script: String) throws {
    let log = StateLog()
    let target = TestServer(script: script, arguments: ["--host", "127.0.0.1", "--port", "0", "--token", serverToken])
    defer { target.terminate() }
    let targetPort = try target.start()
    let redirector = TestServer(script: script,
                                arguments: ["--host", "127.0.0.1", "--port", "0", "--token", serverToken,
                                            "--redirect", "http://127.0.0.1:\(targetPort)/api/websocket"])
    defer { redirector.terminate() }
    let port = try redirector.start()
    let driver = makeDriver(log)
    driver.configure(server: SensorServer(enabled: true, url: "http://127.0.0.1:\(port)"), token: serverToken,
                     items: [testItem])

    guard waitUntil({ redirector.countLines(starting: "redirected") > 0 }) else {
        throw StepFailure(step: "redirect", message: "the redirecting server received no handshake within 20 s")
    }
    // Let any follow-up run for a few seconds, then check what reached the target.
    _ = waitUntil(seconds: 3) { false }
    guard !log.states.contains(where: { ($0["connection"] as? String) == "connected" }) else {
        throw StepFailure(step: "redirect", message: "the connection was reported as connected through a redirect")
    }
    guard target.countLines(starting: "connect ") == 0, target.countLines(starting: "message ") == 0 else {
        throw StepFailure(step: "redirect", message: "the redirect target received a WebSocket upgrade or a message")
    }
    print("ok: redirect: the handshake redirect was not followed and the target received nothing")

    driver.shutdown()
    driver.flush()
    try quitServer(target, step: "quit redirect target")
    try quitServer(redirector, step: "quit redirecting server")
}

@main
private struct HaEndToEndTests {
    static func main() {
        // A write to a server that already exited must fail as an error, not end the test with SIGPIPE.
        _ = signal(SIGPIPE, SIG_IGN)
        guard CommandLine.arguments.count == 4 else {
            report("usage: ha-end-to-end-tests <path to ha-test-server.mjs> <tls certificate> <tls key>")
            exit(2)
        }
        let script = CommandLine.arguments[1]
        let certificate = CommandLine.arguments[2]
        let key = CommandLine.arguments[3]
        do {
            try connectReceiveFollowAndReconnect(script: script)
            try wrongTokenIsAuthError(script: script)
            try unavailableEntityIsOffline(script: script)
            try browseListsEntitiesReadOnly(script: script)
            try tlsUntrustedIsReportedWithoutConnecting(script: script, certificate: certificate, key: key)
            try redirectIsNotFollowed(script: script)
            try secretsStayOutOfSubmittedCommands(script: script)
            try stalledServerDropsTheLinkAndRecovers(script: script)
        } catch let failure as StepFailure {
            report("Home Assistant end-to-end test failed at step \"\(failure.step)\": \(failure.message)")
            exit(1)
        } catch {
            report("Home Assistant end-to-end test failed: \(error)")
            exit(1)
        }
        print("Home Assistant end-to-end tests passed")
    }

    private static func report(_ text: String) {
        _ = try? FileHandle.standardError.write(contentsOf: Data(redacted(text + "\n").utf8))
    }
}
