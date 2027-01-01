import Foundation

/// Schedules `fire` once after `delay` seconds and returns a closure that cancels it. `fire` never runs inside the call.
typealias HaScheduler = (TimeInterval, @escaping () -> Void) -> () -> Void

/// Shell side of the Home Assistant core. It owns the handle and the transport, runs the effects of every reply in order,
/// keeps one timer armed for the core's next deadline, and runs the `sensor_tick` timer.
///
/// All state lives on one serial queue. The public methods return at once and their work runs on that queue; the
/// timers and transport callbacks hop onto it too. Times are milliseconds from `clock`, which must be monotonic.
final class HaDriver {
    /// Milliseconds of monotonic uptime. It stops while the computer sleeps, so a night's sleep is not an outage.
    static let uptimeClock: () -> Double = { ProcessInfo.processInfo.systemUptime * 1000 }

    private static let timerQueue = DispatchQueue(label: "com.telaviva.ha-timer")

    /// Schedules on a private queue with a work item, so the fire never runs inside the call.
    static let dispatchScheduler: HaScheduler = { delay, fire in
        let item = DispatchWorkItem(block: fire)
        HaDriver.timerQueue.asyncAfter(deadline: .now() + delay, execute: item)
        return { item.cancel() }
    }

    /// The configuration last sent with `configure`. A new `configure` is sent only when it differs.
    private struct Configuration: Equatable {
        var server: SensorServer
        var token: String
        var items: [SensorItem]
    }

    private let bridge: HaStepping
    private let transport: HaTransport
    private let submit: (String) -> Void
    private let clock: () -> Double
    private let scheduler: HaScheduler
    private let queue = DispatchQueue(label: "com.telaviva.ha-driver")

    // Everything below is read and written on `queue` only.
    private var stopped = false
    /// Set when shutdown starts. From then on a reply runs its close effects only, so nothing opens, sends or submits.
    private var closing = false
    private var lastConfiguration: Configuration?
    /// Connections opened and not yet closed. Effects and events for any other connection are ignored.
    private var openConnections = Set<UInt64>()
    /// Deadline of the armed timer, in milliseconds of `clock`. Nil when no timer is armed.
    private var armedDeadline: Double?
    private var cancelTimer: (() -> Void)?
    /// Advanced whenever a timer is armed or cancelled, so a fire from an older arming is ignored.
    private var timerEpoch: UInt64 = 0
    private var cancelSensorTick: (() -> Void)?
    /// Deadline of the pending sensor tick, in milliseconds of `clock`. Nil when no tick is pending.
    private var sensorTickDue: Double?
    private var sensorTickEpoch: UInt64 = 0

    init(bridge: HaStepping, transport: HaTransport, submit: @escaping (String) -> Void,
         clock: @escaping () -> Double = HaDriver.uptimeClock,
         scheduler: @escaping HaScheduler = HaDriver.dispatchScheduler) {
        self.bridge = bridge
        self.transport = transport
        self.submit = submit
        self.clock = clock
        self.scheduler = scheduler
        transport.onOpened = { [weak self] connection in
            self?.queue.async { self?.transportOpened(connection) }
        }
        transport.onReceived = { [weak self] connection, data in
            self?.queue.async { self?.transportReceived(connection, data) }
        }
        transport.onClosed = { [weak self] connection, code in
            self?.queue.async { self?.transportClosed(connection, code) }
        }
    }

    /// The production driver: the Rust handle and the WebSocket transport.
    convenience init(submit: @escaping (String) -> Void) {
        self.init(bridge: HaBridge(), transport: NetworkHaTransport(), submit: submit)
    }

    // MARK: Public API

    /// The current time in whole milliseconds of `clock`: the `now_ms` of every event, and the clock of the UI.
    func nowMs() -> Int {
        let value = clock()
        guard value.isFinite, value > 0 else { return 0 }
        return Int(value)
    }

    /// Sends `configure` when the server, the token or the items differ from the last configuration sent.
    func configure(server: SensorServer, token: String, items: [SensorItem]) {
        let configuration = Configuration(server: server, token: token, items: items)
        queue.async { [weak self] in self?.configureNow(configuration) }
    }

    /// Opens the browse session, which lists the entities and tests the connection.
    func browseStart(server: SensorServer, token: String) {
        queue.async { [weak self] in
            self?.dispatch("browse_start", ["url": server.url, "token": token])
        }
    }

    /// Closes the browse session and forgets its list.
    func browseStop() {
        queue.async { [weak self] in self?.dispatch("browse_stop") }
    }

    /// Asks the core for the entity list. `completion` runs on the main queue with the list, or with nil when the
    /// browse session is not open or the bridge failed.
    func browseList(completion: @escaping (SensorBrowseResult?) -> Void) {
        queue.async { [weak self] in
            let browse = self?.dispatch("browse_list")?.browse
            DispatchQueue.main.async { completion(browse) }
        }
    }

    /// Tells the core that the computer is going to sleep.
    func suspend() {
        queue.async { [weak self] in self?.dispatch("suspend") }
    }

    /// Tells the core that the computer has woken, so the sessions retry at once.
    func resume() {
        queue.async { [weak self] in self?.dispatch("resume") }
    }

    /// Submits `{"type":"sensor_tick","at_ms":...}` after `afterMs`. A pending tick that is due earlier than the new
    /// request stays armed, so frequent calls cannot delay it; a request due earlier replaces it. Nil cancels it.
    func setSensorTick(afterMs: Int?) {
        queue.async { [weak self] in self?.setSensorTickNow(afterMs) }
    }

    /// Stops the driver: the browse session closes, the main session is disabled, the timers stop, and every open
    /// connection closes. Later calls do nothing.
    func shutdown() {
        queue.async { [weak self] in self?.shutdownNow() }
    }

    /// Blocks until the work queued so far has run. Tests use it; the app does not need it.
    func flush() {
        queue.sync {}
    }

    // MARK: Queue work

    private func configureNow(_ configuration: Configuration) {
        guard !stopped, configuration != lastConfiguration else { return }
        lastConfiguration = configuration
        dispatch("configure", HaDriver.configureFields(configuration))
    }

    /// The fields of a `configure` event. The token travels to the core only; nothing here logs it.
    private static func configureFields(_ configuration: Configuration) -> [String: Any] {
        ["server": configuration.server.json, "token": configuration.token,
         "items": configuration.items.map { $0.json }]
    }

    private func setSensorTickNow(_ afterMs: Int?) {
        guard !stopped else { return }
        guard let afterMs else {
            cancelPendingSensorTick()
            return
        }
        let delay = max(0, afterMs)
        let due = clock() + Double(delay)
        // The pending tick is due earlier, so the snapshots that keep asking for a later tick do not push it back.
        if let pending = sensorTickDue, pending <= due { return }
        cancelPendingSensorTick()
        sensorTickDue = due
        let epoch = sensorTickEpoch
        cancelSensorTick = scheduler(TimeInterval(delay) / 1000) { [weak self] in
            self?.queue.async { self?.fireSensorTick(epoch) }
        }
    }

    /// Cancels the pending sensor tick, if any. A fire from the cancelled timer is ignored, because the epoch moves on.
    private func cancelPendingSensorTick() {
        cancelSensorTick?()
        cancelSensorTick = nil
        sensorTickDue = nil
        sensorTickEpoch += 1
    }

    /// Runs when the sensor tick is due. A fire from a cancelled or replaced tick does nothing.
    private func fireSensorTick(_ epoch: UInt64) {
        guard !stopped, epoch == sensorTickEpoch else { return }
        cancelSensorTick = nil
        sensorTickDue = nil
        guard let text = HaDriver.jsonText(["type": "sensor_tick", "at_ms": nowMs()]) else { return }
        submit(text)
    }

    private func shutdownNow() {
        guard !stopped else { return }
        // The replies to the two events below run their close effects only, as on Windows: the disabling configure
        // also returns a sensor_state, which must not be submitted while the driver stops.
        closing = true
        dispatch("browse_stop")
        // The main session is disabled through the core, so the core closes its own sockets.
        var disabled = lastConfiguration ?? Configuration(server: .defaults, token: "", items: [])
        disabled.server.enabled = false
        dispatch("configure", HaDriver.configureFields(disabled))
        stopped = true
        cancelTimer?()
        cancelTimer = nil
        armedDeadline = nil
        timerEpoch += 1
        cancelPendingSensorTick()
        // Any connection the core did not close itself is closed here.
        for connection in openConnections {
            transport.close(connection: connection)
        }
        openConnections.removeAll()
    }

    /// Steps the handle with one event, then runs the reply. Returns the reply, or nil when the driver has stopped or
    /// the bridge failed.
    @discardableResult
    private func dispatch(_ type: String, _ fields: [String: Any] = [:]) -> HaResult? {
        guard !stopped else { return nil }
        var event = fields
        event["type"] = type
        event["now_ms"] = nowMs()
        guard let result = bridge.step(event) else { return nil }
        execute(result)
        return result
    }

    /// Runs the effects of one reply in order, then re-arms the deadline timer.
    private func execute(_ result: HaResult) {
        for effect in result.effects {
            guard !stopped else { return }
            // While shutdown runs, only the close effects run.
            if closing && !effect.isClose { continue }
            switch effect {
            case .open(let connection, let url):
                // A reused id closes the old socket first, so the transport never holds two for one connection.
                if !openConnections.insert(connection).inserted {
                    transport.close(connection: connection)
                }
                transport.open(connection: connection, url: url)
            case .send(let connection, let text):
                if openConnections.contains(connection) {
                    transport.send(connection: connection, text: text)
                }
            case .close(let connection):
                if openConnections.remove(connection) != nil {
                    transport.close(connection: connection)
                }
            case .submitCommand(let json):
                submit(json)
            }
        }
        rearm(deadline: result.nextDeadline)
    }

    /// Keeps one timer armed for `deadline`, in milliseconds of `clock`. A nil deadline cancels it.
    private func rearm(deadline: Double?) {
        guard !stopped else { return }
        guard let deadline else {
            cancelTimer?()
            cancelTimer = nil
            armedDeadline = nil
            timerEpoch += 1
            return
        }
        guard deadline != armedDeadline else { return }
        cancelTimer?()
        timerEpoch += 1
        let epoch = timerEpoch
        armedDeadline = deadline
        cancelTimer = scheduler(max(0, deadline - clock()) / 1000) { [weak self] in
            self?.queue.async { self?.onTimer(epoch) }
        }
    }

    /// Runs when the armed deadline is due. A fire from an older arming, or after shutdown, does nothing.
    private func onTimer(_ epoch: UInt64) {
        guard !stopped, epoch == timerEpoch, armedDeadline != nil else { return }
        // Cleared before the tick, so the reply may arm a new timer, even for the same deadline.
        cancelTimer = nil
        armedDeadline = nil
        dispatch("tick")
    }

    // MARK: Transport events

    private func transportOpened(_ connection: UInt64) {
        guard openConnections.contains(connection) else { return }
        dispatch("opened", ["connection": connection])
    }

    private func transportReceived(_ connection: UInt64, _ data: Data) {
        guard !stopped, openConnections.contains(connection) else { return }
        // A message above 16 MiB is refused here, so the core never sees it, and the connection closes as closed. Any other
        // message, an empty one included, goes to the core, which closes a message that is not JSON as a protocol error.
        if data.count > HaBridge.maximumMessageBytes {
            endRefused(connection, code: "closed")
            return
        }
        guard let result = bridge.receive(connection: connection, nowMs: nowMs(), data: data) else { return }
        execute(result)
    }

    /// Closes a connection whose message the driver refuses, and tells the core that it closed with `code`.
    private func endRefused(_ connection: UInt64, code: String) {
        openConnections.remove(connection)
        transport.close(connection: connection)
        dispatch("closed", ["connection": connection, "error": code])
    }

    private func transportClosed(_ connection: UInt64, _ code: String?) {
        guard openConnections.remove(connection) != nil else { return }
        dispatch("closed", ["connection": connection, "error": HaDriver.nullable(code)])
    }

    // MARK: Helpers

    /// Serializes a command for `submit`, or returns nil when JSON cannot carry the object.
    private static func jsonText(_ object: [String: Any]) -> String? {
        guard JSONSerialization.isValidJSONObject(object),
              let data = try? JSONSerialization.data(withJSONObject: object) else { return nil }
        return String(data: data, encoding: .utf8)
    }

    private static func nullable(_ text: String?) -> Any {
        guard let text else { return NSNull() }
        return text
    }
}
