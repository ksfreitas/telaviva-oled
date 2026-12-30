import Foundation

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else { fatalError("MqttDriverTests: \(message)") }
}

/// Collects what the driver does, in order. The fake transport and the submit closure share it, so the order across
/// them is kept. Nothing here is a real host or password.
private final class Recorder {
    private let lock = NSLock()
    private var storedEntries: [String] = []
    private var storedSubmits: [String] = []

    func record(_ entry: String) {
        lock.lock(); defer { lock.unlock() }
        storedEntries.append(entry)
    }

    /// Records one submitted command. The entries also get "submit" at this point.
    func submit(_ json: String) {
        lock.lock(); defer { lock.unlock() }
        storedSubmits.append(json)
        storedEntries.append("submit")
    }

    var entries: [String] {
        lock.lock(); defer { lock.unlock() }
        return storedEntries
    }

    var submits: [String] {
        lock.lock(); defer { lock.unlock() }
        return storedSubmits
    }
}

/// A clock the test moves by hand, in milliseconds. The driver reads it on its own queue, so it locks.
private final class TestClock {
    private let lock = NSLock()
    private var value: Double

    init(_ milliseconds: Double) {
        value = milliseconds
    }

    var now: Double {
        get {
            lock.lock(); defer { lock.unlock() }
            return value
        }
        set {
            lock.lock(); defer { lock.unlock() }
            value = newValue
        }
    }
}

/// Keeps the timers the driver schedules, and fires them by hand. Cancelled timers never fire.
private final class TestScheduler {
    private final class ScheduledTimer {
        let delay: TimeInterval
        let fire: () -> Void
        var cancelled = false
        var fired = false

        init(delay: TimeInterval, fire: @escaping () -> Void) {
            self.delay = delay
            self.fire = fire
        }
    }

    private let lock = NSLock()
    private var timers: [ScheduledTimer] = []

    /// The scheduler the driver is given.
    func schedule(_ delay: TimeInterval, _ fire: @escaping () -> Void) -> () -> Void {
        let timer = ScheduledTimer(delay: delay, fire: fire)
        lock.lock()
        timers.append(timer)
        lock.unlock()
        return {
            self.lock.lock()
            timer.cancelled = true
            self.lock.unlock()
        }
    }

    /// The delays, in seconds, of every timer scheduled so far, oldest first.
    var scheduledDelays: [TimeInterval] {
        lock.lock(); defer { lock.unlock() }
        return timers.map { $0.delay }
    }

    /// The delays of the timers still waiting to fire, oldest first.
    var active: [TimeInterval] {
        lock.lock(); defer { lock.unlock() }
        return timers.filter { !$0.cancelled && !$0.fired }.map { $0.delay }
    }

    /// Fires the newest timer that is still waiting. Returns false when none is waiting.
    @discardableResult
    func fireNewest() -> Bool {
        lock.lock()
        let waiting = timers.last(where: { !$0.cancelled && !$0.fired })
        waiting?.fired = true
        lock.unlock()
        guard let timer = waiting else { return false }
        timer.fire()
        return true
    }
}

/// Records the driver's socket calls into the shared recorder. The test raises socket events through the callbacks.
private final class TestTransport: MqttTransport {
    var onOpened: ((UInt64) -> Void)?
    var onReceived: ((UInt64, Data) -> Void)?
    var onClosed: ((UInt64, String?) -> Void)?
    private let recorder: Recorder

    init(recorder: Recorder) {
        self.recorder = recorder
    }

    func open(connection: UInt64, host: String, port: Int, tls: Bool) {
        recorder.record("open \(connection) \(host):\(port) tls=\(tls)")
    }

    func send(connection: UInt64, data: Data) {
        recorder.record("send \(connection) \(data.count)")
    }

    func close(connection: UInt64) {
        recorder.record("close \(connection)")
    }
}

/// Replies to the driver with scripted effects, and records every event and every received packet.
private final class TestBridge: MqttStepping {
    /// The effects of the next replies, one list per call. Calls past the end of the list get no effects.
    var scriptedEffects: [[MqttEffect]] = []
    /// The deadline every reply carries.
    var nextDeadline: Double?
    /// The browse value every reply carries.
    var browse: SensorBrowseResult?
    private(set) var events: [[String: Any]] = []
    private(set) var receives: [(connection: UInt64, nowMs: Int, data: Data)] = []

    func step(_ event: [String: Any]) -> MqttResult? {
        events.append(event)
        return reply()
    }

    func receive(connection: UInt64, nowMs: Int, data: Data) -> MqttResult? {
        receives.append((connection: connection, nowMs: nowMs, data: data))
        return reply()
    }

    private func reply() -> MqttResult {
        let effects = scriptedEffects.isEmpty ? [] : scriptedEffects.removeFirst()
        return MqttResult(effects: effects, nextDeadline: nextDeadline, browse: browse)
    }

    /// The `type` of every event stepped so far, in order.
    var eventTypes: [String] {
        events.compactMap { $0["type"] as? String }
    }
}

/// A driver wired to the fakes. The clock starts at 1,000 ms.
private final class Harness {
    let recorder: Recorder
    let bridge: TestBridge
    let transport: TestTransport
    let clock: TestClock
    let scheduler: TestScheduler
    let driver: MqttDriver

    init() {
        let recorder = Recorder()
        let bridge = TestBridge()
        let transport = TestTransport(recorder: recorder)
        let clock = TestClock(1_000)
        let scheduler = TestScheduler()
        self.recorder = recorder
        self.bridge = bridge
        self.transport = transport
        self.clock = clock
        self.scheduler = scheduler
        self.driver = MqttDriver(bridge: bridge, transport: transport,
                                 submit: { json in recorder.submit(json) },
                                 clock: { clock.now },
                                 scheduler: scheduler.schedule)
    }

    /// Blocks until the driver has run the work queued so far.
    func settle() {
        driver.flush()
    }
}

private let testServer = SensorServer(enabled: true, host: "192.168.1.10", port: 1_883, username: "", tls: false)

private func testItem(_ id: String = "s-1f3a") -> SensorItem {
    SensorItem(id: id, name: "Office light", kind: .numeric, topic: "zigbee2mqtt/office", field: "/illuminance",
               availabilityTopic: "", present: nil, absent: nil)
}

@main
private struct MqttDriverTests {
    static func main() {
        effectsRunInOrder()
        sendAndCloseFollowTheOpenConnections()
        transportEventsStopAtTheConnectionTheCoreClosed()
        deadlineArmsOneTimerAndTicksAtIt()
        unchangedDeadlineKeepsItsTimer()
        suspendAndResumeAreForwarded()
        configureSendsOnlyRealChanges()
        sensorTickTimerReplacesAndCancels()
        earlierPendingSensorTickIsKept()
        browseSessionAndListReachTheMainQueue()
        shutdownStopsEverything()
        nowMsFollowsTheClock()
        defaultConfigurationOpensNoSocket()
        print("MQTT driver tests passed")
    }

    /// Effects run in the order the core returned them, and a submit reaches the submit closure unchanged.
    private static func effectsRunInOrder() {
        let h = Harness()
        h.bridge.scriptedEffects = [[
            .open(connection: 7, host: "192.168.1.10", port: 1_883, tls: false),
            .send(connection: 7, data: Data([0xC0, 0x00])),
            .submitCommand(json: "{\"type\":\"sensor_state\"}"),
            .close(connection: 7)
        ]]
        h.driver.configure(server: testServer, password: "", items: [])
        h.settle()
        expect(h.recorder.entries == ["open 7 192.168.1.10:1883 tls=false", "send 7 2", "submit", "close 7"],
               "effects run in the order the core returned them")
        expect(h.recorder.submits == ["{\"type\":\"sensor_state\"}"], "the command reaches submit unchanged")
        expect(h.bridge.eventTypes == ["configure"], "configure is the event that was stepped")
    }

    /// Send and close only act on connections the driver has open.
    private static func sendAndCloseFollowTheOpenConnections() {
        let h = Harness()
        h.bridge.scriptedEffects = [[.send(connection: 9, data: Data([0x01])), .close(connection: 9)]]
        h.driver.configure(server: testServer, password: "", items: [])
        h.settle()
        expect(h.recorder.entries.isEmpty, "send and close for a connection that was never opened reach no socket")
    }

    /// Socket events reach the core while the connection is open. After the driver closes one, late events for it
    /// are dropped, whether the core or the socket ended it.
    private static func transportEventsStopAtTheConnectionTheCoreClosed() {
        let h = Harness()
        h.bridge.scriptedEffects = [[.open(connection: 7, host: "192.168.1.10", port: 1_883, tls: false)]]
        h.driver.configure(server: testServer, password: "", items: [])
        h.settle()

        h.transport.onOpened?(7)
        h.transport.onReceived?(7, Data([0x20, 0x02]))
        h.settle()
        expect(h.bridge.eventTypes.last == "opened", "the core hears that the connection opened")
        expect(h.bridge.receives.count == 1 && h.bridge.receives[0].connection == 7
               && h.bridge.receives[0].data == Data([0x20, 0x02]),
               "received bytes reach the core for the open connection")

        h.transport.onClosed?(7, "unreachable")
        h.settle()
        expect(h.bridge.eventTypes.last == "closed", "the core hears that the connection closed")
        expect((h.bridge.events.last?["error"] as? String) == "unreachable", "the closed event carries the transport code")

        let eventsBefore = h.bridge.events.count
        let receivesBefore = h.bridge.receives.count
        h.transport.onReceived?(7, Data([0x20, 0x02]))
        h.transport.onOpened?(7)
        h.transport.onClosed?(7, nil)
        h.settle()
        expect(h.bridge.events.count == eventsBefore && h.bridge.receives.count == receivesBefore,
               "late events for a connection that already closed never reach the core")

        // A connection the core closes itself: its late socket events are dropped too.
        h.bridge.scriptedEffects = [[.open(connection: 8, host: "192.168.1.10", port: 1_883, tls: false)],
                                    [.close(connection: 8)]]
        h.driver.suspend()
        h.driver.resume()
        h.settle()
        expect(h.recorder.entries.last == "close 8", "the core's close reaches the transport")
        let afterClose = h.bridge.events.count
        let receivesAfterClose = h.bridge.receives.count
        h.transport.onReceived?(8, Data([0x20, 0x02]))
        h.transport.onClosed?(8, nil)
        h.settle()
        expect(h.bridge.events.count == afterClose && h.bridge.receives.count == receivesAfterClose,
               "events for a connection the core closed are dropped")
    }

    /// One deadline arms one timer, which sends `tick` at that time, and a nil deadline leaves no timer.
    private static func deadlineArmsOneTimerAndTicksAtIt() {
        let h = Harness()
        h.clock.now = 150_000
        h.bridge.nextDeadline = 150_500
        h.driver.configure(server: testServer, password: "", items: [])
        h.settle()
        expect(h.scheduler.active == [0.5], "the timer waits for the deadline, in seconds")

        h.clock.now = 150_500
        h.bridge.nextDeadline = nil
        h.scheduler.fireNewest()
        h.settle()
        expect(h.bridge.eventTypes.last == "tick", "the deadline sends tick")
        expect((h.bridge.events.last?["now_ms"] as? Int) == 150_500, "the tick carries the clock")
        expect(h.scheduler.active.isEmpty, "a nil deadline leaves no timer waiting")
    }

    /// A reply with the deadline already armed does not replace the timer.
    private static func unchangedDeadlineKeepsItsTimer() {
        let h = Harness()
        h.bridge.nextDeadline = 5_000
        h.driver.configure(server: testServer, password: "", items: [])
        h.settle()
        h.driver.suspend()
        h.driver.resume()
        h.settle()
        expect(h.scheduler.scheduledDelays.count == 1, "the same deadline keeps the timer already armed")
        expect(h.scheduler.active == [4.0], "the timer waits 4 seconds from the clock at 1,000 ms")
    }

    private static func suspendAndResumeAreForwarded() {
        let h = Harness()
        h.driver.suspend()
        h.driver.resume()
        h.settle()
        expect(h.bridge.eventTypes == ["suspend", "resume"], "suspend and resume reach the core in order")
        expect((h.bridge.events.first?["now_ms"] as? Int) == 1_000, "every event carries now_ms")
    }

    /// `configure` is sent only when the server, the password or the items differ from the last one sent.
    private static func configureSendsOnlyRealChanges() {
        let h = Harness()
        let item = testItem()
        h.driver.configure(server: testServer, password: "pw", items: [item])
        h.driver.configure(server: testServer, password: "pw", items: [item])
        h.settle()
        expect(h.bridge.eventTypes == ["configure"], "an identical configuration is sent once")
        expect((h.bridge.events.first?["password"] as? String) == "pw", "the password is passed to the core")

        h.driver.configure(server: testServer, password: "other", items: [item])
        h.settle()
        expect(h.bridge.eventTypes.count == 2, "a new password is a real change")

        var moved = testServer
        moved.port = 8_883
        h.driver.configure(server: moved, password: "other", items: [item])
        h.settle()
        expect(h.bridge.eventTypes.count == 3, "a new server address is a real change")

        var renamed = item
        renamed.name = "Desk"
        h.driver.configure(server: moved, password: "other", items: [renamed])
        h.settle()
        expect(h.bridge.eventTypes.count == 4, "a changed item is a real change")

        h.driver.configure(server: moved, password: "other", items: [renamed])
        h.settle()
        expect(h.bridge.eventTypes.count == 4, "repeating the last configuration sends nothing")
    }

    /// The sensor tick submits one command at its time. A new request replaces the pending one, and nil cancels it.
    private static func sensorTickTimerReplacesAndCancels() {
        let h = Harness()
        h.clock.now = 10_000
        h.driver.setSensorTick(afterMs: 1_500)
        h.settle()
        expect(h.scheduler.active == [1.5], "the tick waits the requested time")

        h.driver.setSensorTick(afterMs: 2_000)
        h.driver.setSensorTick(afterMs: 500)
        h.settle()
        expect(h.scheduler.active == [0.5], "a new tick replaces the pending one")

        h.clock.now = 10_500
        h.scheduler.fireNewest()
        h.settle()
        expect(h.recorder.submits.count == 1, "the tick submits one command")
        let command = (try? JSONSerialization.jsonObject(with: Data(h.recorder.submits[0].utf8))) as? [String: Any]
        expect((command?["type"] as? String) == "sensor_tick", "the command is a sensor_tick")
        expect((command?["at_ms"] as? Int) == 10_500, "the command carries the clock at the tick")

        h.driver.setSensorTick(afterMs: 100)
        h.driver.setSensorTick(afterMs: nil)
        h.settle()
        expect(h.scheduler.active.isEmpty, "nil cancels the pending tick")
        expect(h.scheduler.fireNewest() == false, "no timer is left to fire")
        h.settle()
        expect(h.recorder.submits.count == 1, "a cancelled tick submits nothing")
    }

    /// A pending tick that is due earlier than a new request stays armed, so snapshots that keep asking for a later tick
    /// cannot delay it. Once it fires, the next request schedules normally.
    private static func earlierPendingSensorTickIsKept() {
        let h = Harness()
        h.clock.now = 10_000
        h.driver.setSensorTick(afterMs: 1_000)
        h.driver.setSensorTick(afterMs: 3_000)
        h.driver.setSensorTick(afterMs: 2_000)
        h.settle()
        expect(h.scheduler.scheduledDelays == [1.0], "later requests schedule no new timer while an earlier tick is pending")
        expect(h.scheduler.active == [1.0], "the earlier tick stays armed")

        h.clock.now = 11_000
        h.scheduler.fireNewest()
        h.settle()
        expect(h.recorder.submits.count == 1, "the kept tick submits once at its own time")

        h.clock.now = 11_200
        h.driver.setSensorTick(afterMs: 2_000)
        h.settle()
        expect(h.scheduler.scheduledDelays == [1.0, 2.0] && h.scheduler.active == [2.0],
               "after the tick fired, the next request schedules normally")
    }

    /// The browse session is started, listed and stopped in order, and the list reaches the completion on the main queue.
    private static func browseSessionAndListReachTheMainQueue() {
        let h = Harness()
        h.bridge.browse = SensorBrowseResult(state: "connected", error: nil, truncated: false, topics: [])
        var delivered = false
        var listed: SensorBrowseResult?
        var onMain = false
        h.driver.browseStart(server: testServer, password: "pw")
        h.driver.browseList { result in
            onMain = Thread.isMainThread
            listed = result
            delivered = true
        }
        expect(waitUntil { delivered }, "browseList calls back")
        expect(onMain, "the browse list completion runs on the main queue")
        expect(listed == h.bridge.browse, "the completion receives the decoded list")

        h.driver.browseStop()
        h.settle()
        expect(h.bridge.eventTypes == ["browse_start", "browse_list", "browse_stop"],
               "the browse session is started, listed and stopped in order")
    }

    /// Shutdown stops the browse session, disables the main one, cancels both timers, closes what is still open, and
    /// then ignores every later call.
    private static func shutdownStopsEverything() {
        let h = Harness()
        h.bridge.nextDeadline = 9_000
        h.bridge.scriptedEffects = [[.open(connection: 7, host: "192.168.1.10", port: 1_883, tls: false)]]
        h.driver.configure(server: testServer, password: "", items: [])
        h.driver.setSensorTick(afterMs: 5_000)
        h.settle()
        expect(h.scheduler.active.count == 2, "the deadline and the sensor tick are waiting")

        h.driver.shutdown()
        h.settle()
        expect(Array(h.bridge.eventTypes.suffix(2)) == ["browse_stop", "configure"],
               "shutdown stops the browse session and then disables the main one")
        expect((h.bridge.events.last?["server"] as? [String: Any])?["enabled"] as? Bool == false,
               "the final configure disables the server")
        expect(h.recorder.entries.last == "close 7", "a connection the core left open is closed")
        expect(h.scheduler.active.isEmpty, "shutdown cancels both timers")

        let eventsBefore = h.bridge.events.count
        h.driver.configure(server: testServer, password: "new", items: [])
        h.driver.suspend()
        h.driver.setSensorTick(afterMs: 10)
        h.settle()
        expect(h.bridge.events.count == eventsBefore, "nothing reaches the core after shutdown")
        expect(h.scheduler.active.isEmpty, "nothing is scheduled after shutdown")
    }

    /// `nowMs` is the clock in whole milliseconds, for the UI as well as the events.
    private static func nowMsFollowsTheClock() {
        let h = Harness()
        h.clock.now = 1_234.9
        expect(h.driver.nowMs() == 1_234, "nowMs is the clock in whole milliseconds")
    }

    /// With the real core, a default configuration opens no socket, and an enabled server opens one to its address.
    private static func defaultConfigurationOpensNoSocket() {
        #if TELAVIVA_CORE
        let recorder = Recorder()
        let transport = TestTransport(recorder: recorder)
        let driver = MqttDriver(bridge: MqttBridge(), transport: transport, submit: { _ in },
                                clock: { 1_000 }, scheduler: { _, _ in return {} })
        driver.configure(server: .defaults, password: "", items: [])
        driver.flush()
        expect(recorder.entries.isEmpty, "the default configuration opens no socket")

        driver.configure(server: SensorServer(enabled: true, host: "127.0.0.1", port: 1_883, username: "",
                                              tls: false),
                         password: "", items: [])
        driver.flush()
        expect(recorder.entries.count == 1 && recorder.entries[0].hasSuffix("127.0.0.1:1883 tls=false"),
               "an enabled server opens one plain socket to its address")
        driver.shutdown()
        driver.flush()
        #endif
    }

    private static func waitUntil(timeout: TimeInterval = 5, _ predicate: () -> Bool) -> Bool {
        let deadline = Date(timeIntervalSinceNow: timeout)
        while !predicate() && Date() < deadline {
            _ = RunLoop.main.run(mode: .default, before: Date(timeIntervalSinceNow: 0.01))
        }
        return predicate()
    }
}
