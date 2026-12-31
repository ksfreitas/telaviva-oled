import Foundation
import Combine

/// What the Keychain holds for one server, as the Sensors page shows it.
enum SensorPasswordState: Equatable {
    /// No password is stored for the address and port.
    case absent
    /// A password is stored, so the page shows the "saved" placeholder.
    case saved
    /// An item is stored but cannot be read, so the page asks for the password again.
    case unreadable
}

/// The password state of the server the Sensors page last asked about. `key` is the Keychain account, "host:port",
/// so the page can ignore an answer that belongs to another server.
struct SensorPasswordStatus: Equatable {
    let key: String
    let state: SensorPasswordState
}

/// Owns the MQTT driver and the sensor passwords, and sends the sensor settings to the driver.
///
/// Every method runs on the main thread. The driver has its own queue and reaches the core through `submit`, which is
/// safe from any thread. A password is read from the Keychain once per server and kept in memory by "host:port", so
/// the Keychain is not asked again on every snapshot.
final class SensorService: ObservableObject {
    /// The password state of the server the Sensors page last asked about; nil before the first question.
    @Published private(set) var passwordStatus: SensorPasswordStatus?

    private let submit: (String) -> Void
    /// Created on first use and kept until `stop`, so its shutdown work still runs after the reference would end.
    private var driver: MqttDriver?
    /// The sensor settings and the core's next tick from the last snapshot that carried them.
    private var latest: SensorSettings?
    private var nextTickMs: Int?
    /// What the Keychain answered, by "host:port". Saves and deletions write here as well.
    private var reads: [String: SensorPasswordRead] = [:]
    /// Callbacks that wait for a read in progress, by "host:port". One Keychain read answers all of them.
    private var waiting: [String: [(SensorPasswordRead) -> Void]] = [:]
    /// Counts the saves and deletions. A read that started before a change is stale, so its callbacks ask again.
    private var generation: UInt64 = 0
    /// Set by `stop`. Later calls do nothing, so no driver is created during shutdown.
    private var stopped = false

    init(submit: @escaping (String) -> Void) {
        self.submit = submit
    }

    // MARK: Snapshot and lifecycle

    /// Called with every core snapshot. The driver is created only once the sensor settings leave their defaults.
    func publish(sensors: SensorSettings?, nextTickMs: Int?) {
        guard !stopped, let sensors else { return }
        if driver == nil && sensors == .defaults { return }
        latest = sensors
        self.nextTickMs = nextTickMs
        sendConfiguration()
    }

    /// The computer is going to sleep: the driver tells the core, which holds its sessions.
    func suspend() {
        guard !stopped else { return }
        driver?.suspend()
    }

    /// The computer has woken: the driver tells the core, so the sessions retry at once.
    func resume() {
        guard !stopped else { return }
        driver?.resume()
    }

    /// Shuts the driver down at quit. The driver stays referenced until its shutdown has run. Later calls do nothing.
    func stop() {
        guard !stopped else { return }
        stopped = true
        driver?.shutdown()
    }

    /// The current time in whole milliseconds of the driver's clock, which is the clock of the `received_at_ms` values.
    func nowMs() -> Int {
        let value = MqttDriver.uptimeClock()
        guard value.isFinite, value > 0 else { return 0 }
        return Int(value)
    }

    // MARK: Browse session

    /// Opens the browse session that lists topics and tests the connection, with the saved password of the server.
    func startBrowse(server: SensorServer) {
        guard !stopped else { return }
        withPassword(host: server.host, port: server.port) { [weak self] read in
            guard let self, !self.stopped else { return }
            self.ensureDriver().browseStart(server: server, password: SensorService.password(of: read))
        }
    }

    /// Closes the browse session and forgets its topic list.
    func browseStop() {
        driver?.browseStop()
    }

    /// The topic list of the open browse session, delivered on main. The completion gets nil when no session is open.
    func browseList(_ completion: @escaping (SensorBrowseResult?) -> Void) {
        guard !stopped, let driver else {
            completion(nil)
            return
        }
        driver.browseList(completion: completion)
    }

    // MARK: Passwords

    /// Works out the password state of a server for the page, from the cache or from one Keychain read.
    func refreshPasswordStatus(host: String, port: Int) {
        guard !stopped else { return }
        let key = SensorPasswordStore.account(host: host, port: port)
        withPassword(host: host, port: port) { [weak self] read in
            self?.passwordStatus = SensorPasswordStatus(key: key, state: SensorService.state(of: read))
        }
    }

    /// Stores the password of a server and sends the settings again, so a connection that uses it reconnects with it.
    /// Returns false, and changes nothing, when the Keychain refuses the item.
    @discardableResult
    func savePassword(host: String, port: Int, password: String) -> Bool {
        guard !stopped, SensorPasswordStore.save(password, host: host, port: port) else { return false }
        let key = SensorPasswordStore.account(host: host, port: port)
        generation += 1
        reads[key] = .password(password)
        passwordStatus = SensorPasswordStatus(key: key, state: .saved)
        sendConfiguration()
        return true
    }

    /// Deletes the stored password of a server. The driver gets the new settings with the next snapshot.
    func forgetPassword(host: String, port: Int) {
        SensorPasswordStore.delete(host: host, port: port)
        let key = SensorPasswordStore.account(host: host, port: port)
        generation += 1
        reads[key] = .absent
        passwordStatus = SensorPasswordStatus(key: key, state: .absent)
    }

    /// Erases the passwords that a change of the server leaves behind: the old address's, when its address or port changes
    /// or the server is removed (`newServer` nil). The rule is `SensorPasswordStore.addressesToForget`.
    func forgetPasswords(oldServer: SensorServer, newServer: SensorServer?) {
        for address in SensorPasswordStore.addressesToForget(oldServer: oldServer, newServer: newServer) {
            forgetPassword(host: address.host, port: address.port)
        }
    }

    // MARK: Private

    /// Sends the latest settings to the driver with the password of the configured server, and the next tick. While
    /// that password is still being read, the read's completion calls this again, so nothing goes out without it.
    private func sendConfiguration() {
        guard !stopped, let sensors = latest else { return }
        let server = sensors.server
        var password = ""
        if server.enabled && !server.host.isEmpty {
            let key = SensorPasswordStore.account(host: server.host, port: server.port)
            guard let read = reads[key] else {
                withPassword(host: server.host, port: server.port) { [weak self] _ in self?.sendConfiguration() }
                return
            }
            password = SensorService.password(of: read)
        }
        let current = ensureDriver()
        current.configure(server: server, password: password, items: sensors.items)
        current.setSensorTick(afterMs: nextTickMs)
    }

    /// The driver, created on first use with the production bridge and transport.
    private func ensureDriver() -> MqttDriver {
        if let driver { return driver }
        let created = MqttDriver(submit: submit)
        driver = created
        return created
    }

    /// Calls `then` with the password state of a server: at once when it is cached, otherwise after one Keychain read.
    private func withPassword(host: String, port: Int, then: @escaping (SensorPasswordRead) -> Void) {
        // An empty address has no password, and reading the Keychain for it would only add a prompt.
        guard !host.isEmpty else {
            then(.absent)
            return
        }
        let key = SensorPasswordStore.account(host: host, port: port)
        if let known = reads[key] {
            then(known)
            return
        }
        waiting[key, default: []].append(then)
        // Only the first caller starts the read; the others wait for its answer.
        guard waiting[key]?.count == 1 else { return }
        let started = generation
        SensorPasswordStore.read(host: host, port: port) { [weak self] result in
            guard let self else { return }
            let callbacks = self.waiting.removeValue(forKey: key) ?? []
            if self.generation == started {
                self.reads[key] = result
                callbacks.forEach { $0(result) }
            } else {
                // A save or deletion ran during the read and already wrote the cache, so each callback asks again.
                callbacks.forEach { self.withPassword(host: host, port: port, then: $0) }
            }
        }
    }

    private static func password(of read: SensorPasswordRead) -> String {
        if case .password(let value) = read { return value }
        return ""
    }

    private static func state(of read: SensorPasswordRead) -> SensorPasswordState {
        switch read {
        case .absent: return .absent
        case .password: return .saved
        case .unreadable: return .unreadable
        }
    }
}
