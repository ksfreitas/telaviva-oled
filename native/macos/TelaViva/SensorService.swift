import Foundation
import Combine

/// What the Keychain holds for one server, as the Sensors page shows it.
enum SensorPasswordState: Equatable {
    /// No token is stored for the address.
    case absent
    /// A token is stored, so the page shows the "saved" placeholder.
    case saved
    /// An item is stored but cannot be read, so the page asks for the token again.
    case unreadable
}

/// The token state of the server the Sensors page last asked about. `key` is the normalized address, which is the
/// Keychain account, so the page can ignore an answer that belongs to another server.
struct SensorPasswordStatus: Equatable {
    let key: String
    let state: SensorPasswordState
}

/// Owns the Home Assistant driver and the access tokens, and sends the sensor settings to the driver.
///
/// Every method runs on the main thread. The driver has its own queue and reaches the core through `submit`, which is
/// safe from any thread. A token is read from the Keychain once per server address and kept in memory by that address,
/// so the Keychain is not asked again on every snapshot.
final class SensorService: ObservableObject {
    /// The token state of the server the Sensors page last asked about; nil before the first question.
    @Published private(set) var passwordStatus: SensorPasswordStatus?

    private let submit: (String) -> Void
    /// Created on first use and kept until `stop`, so its shutdown work still runs after the reference would end.
    private var driver: HaDriver?
    /// The sensor settings and the core's next tick from the last snapshot that carried them.
    private var latest: SensorSettings?
    private var nextTickMs: Int?
    /// What the Keychain answered, by normalized address. Saves and deletions write here as well.
    private var reads: [String: SensorPasswordRead] = [:]
    /// Callbacks that wait for a read in progress, by normalized address. One Keychain read answers all of them.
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
        let value = HaDriver.uptimeClock()
        guard value.isFinite, value > 0 else { return 0 }
        return Int(value)
    }

    // MARK: Browse session

    /// Opens the browse session that lists the entities and tests the connection, with the saved token of the server.
    func startBrowse(server: SensorServer) {
        guard !stopped else { return }
        withToken(url: server.url) { [weak self] read in
            guard let self, !self.stopped else { return }
            self.ensureDriver().browseStart(server: server, token: SensorService.token(of: read))
        }
    }

    /// Closes the browse session and forgets its entity list.
    func browseStop() {
        driver?.browseStop()
    }

    /// The entity list of the open browse session, delivered on main. The completion gets nil when no session is open.
    func browseList(_ completion: @escaping (SensorBrowseResult?) -> Void) {
        guard !stopped, let driver else {
            completion(nil)
            return
        }
        driver.browseList(completion: completion)
    }

    /// Normalizes an address as the core does. Nil when the core refuses it, so the page does not save it.
    func normalizedAddress(_ text: String) -> String? {
        HaBridge.normalizedURL(text)
    }

    // MARK: Tokens

    /// Works out the token state of a server for the page, from the cache or from one Keychain read.
    func refreshPasswordStatus(url: String) {
        guard !stopped else { return }
        withToken(url: url) { [weak self] read in
            self?.passwordStatus = SensorPasswordStatus(key: url, state: SensorService.state(of: read))
        }
    }

    /// Stores the token of a server and sends the settings again, so a connection that uses it reconnects with it.
    /// Returns false, and changes nothing, when the Keychain refuses the item.
    @discardableResult
    func savePassword(url: String, token: String) -> Bool {
        guard !stopped, SensorPasswordStore.save(token, url: url) else { return false }
        generation += 1
        reads[url] = .password(token)
        passwordStatus = SensorPasswordStatus(key: url, state: .saved)
        sendConfiguration()
        return true
    }

    /// Deletes the stored token of a server. The driver gets the new settings with the next snapshot.
    func forgetPassword(url: String) {
        SensorPasswordStore.delete(url: url)
        generation += 1
        reads[url] = .absent
        passwordStatus = SensorPasswordStatus(key: url, state: .absent)
    }

    /// Erases the tokens that a change of the server leaves behind: the old address's, when the address changes or the
    /// server is removed (`newServer` nil). The rule is `SensorPasswordStore.addressesToForget`.
    func forgetPasswords(oldServer: SensorServer, newServer: SensorServer?) {
        for url in SensorPasswordStore.addressesToForget(oldServer: oldServer, newServer: newServer) {
            forgetPassword(url: url)
        }
    }

    // MARK: Private

    /// Sends the latest settings to the driver with the token of the configured server, and the next tick. While that token
    /// is still being read, the read's completion calls this again, so nothing goes out without it.
    private func sendConfiguration() {
        guard !stopped, let sensors = latest else { return }
        let server = sensors.server
        var token = ""
        if server.enabled && !server.url.isEmpty {
            guard let read = reads[server.url] else {
                withToken(url: server.url) { [weak self] _ in self?.sendConfiguration() }
                return
            }
            token = SensorService.token(of: read)
        }
        let current = ensureDriver()
        current.configure(server: server, token: token, items: sensors.items)
        current.setSensorTick(afterMs: nextTickMs)
    }

    /// The driver, created on first use with the production bridge and transport.
    private func ensureDriver() -> HaDriver {
        if let driver { return driver }
        let created = HaDriver(submit: submit)
        driver = created
        return created
    }

    /// Calls `then` with the token state of a server address: at once when it is cached, otherwise after one Keychain read.
    private func withToken(url: String, then: @escaping (SensorPasswordRead) -> Void) {
        // An empty address has no token, and reading the Keychain for it would only add a prompt.
        guard !url.isEmpty else {
            then(.absent)
            return
        }
        if let known = reads[url] {
            then(known)
            return
        }
        waiting[url, default: []].append(then)
        // Only the first caller starts the read; the others wait for its answer.
        guard waiting[url]?.count == 1 else { return }
        let started = generation
        SensorPasswordStore.read(url: url) { [weak self] result in
            guard let self else { return }
            let callbacks = self.waiting.removeValue(forKey: url) ?? []
            if self.generation == started {
                self.reads[url] = result
                callbacks.forEach { $0(result) }
            } else {
                // A save or deletion ran during the read and already wrote the cache, so each callback asks again.
                callbacks.forEach { self.withToken(url: url, then: $0) }
            }
        }
    }

    private static func token(of read: SensorPasswordRead) -> String {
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
