import Foundation
import Combine

/// What the Keychain holds for one server, as the Sensors page shows it.
enum SensorTokenState: Equatable {
    /// No token is stored for the address.
    case absent
    /// A token is stored, so the page shows the "saved" placeholder.
    case saved
    /// An item is stored but cannot be read, so the page asks for the token again.
    case unreadable
}

/// The token state of the server the Sensors page last asked about. `key` is the normalized address, which is the
/// Keychain account, so the page can ignore an answer that belongs to another server.
struct SensorTokenStatus: Equatable {
    let key: String
    let state: SensorTokenState
}

/// The token store that SensorService uses. `KeychainSensorTokenStore` is the production one; the tests pass a fake.
protocol SensorTokenStoring: AnyObject {
    /// Reads the token of an address and calls `completion` on the main queue.
    func read(url: String, completion: @escaping (SensorTokenRead) -> Void)
    /// Stores the token of an address. Returns false, and changes nothing, when the store refuses it.
    func save(_ token: String, url: String) -> Bool
    /// Removes the token of an address.
    func delete(url: String)
}

/// The Keychain, through the static calls of `SensorTokenStore`.
final class KeychainSensorTokenStore: SensorTokenStoring {
    func read(url: String, completion: @escaping (SensorTokenRead) -> Void) {
        SensorTokenStore.read(url: url, completion: completion)
    }

    func save(_ token: String, url: String) -> Bool {
        SensorTokenStore.save(token, url: url)
    }

    func delete(url: String) {
        SensorTokenStore.delete(url: url)
    }
}

/// What SensorService needs from the Home Assistant driver. `HaDriver` conforms; the tests pass a fake.
protocol SensorDriving: AnyObject {
    func configure(server: SensorServer, token: String, items: [SensorItem])
    func setSensorTick(afterMs: Int?)
    func browseStart(server: SensorServer, token: String)
    func browseStop()
    func browseList(completion: @escaping (SensorBrowseResult?) -> Void)
    func suspend()
    func resume()
    func shutdown()
}

extension HaDriver: SensorDriving {}

/// Owns the Home Assistant driver and the access tokens, and sends the sensor settings to the driver.
///
/// Every method runs on the main thread. The driver has its own queue and reaches the core through `submit`, which is
/// safe from any thread. A token is read from the store once per server address and kept in memory by that address,
/// so the Keychain is not asked again on every snapshot.
final class SensorService: ObservableObject {
    /// The token state of the server the Sensors page last asked about; nil before the first question.
    @Published private(set) var tokenStatus: SensorTokenStatus?

    private let submit: (String) -> Void
    private let tokens: SensorTokenStoring
    private let makeDriver: (@escaping (String) -> Void) -> SensorDriving
    /// Created on first use and kept until `stop`, so its shutdown work still runs after the reference would end.
    private var driver: SensorDriving?
    /// The sensor settings and the core's next tick from the last snapshot that carried them.
    private var latest: SensorSettings?
    private var nextTickMs: Int?
    /// What the token store answered, by normalized address. Saves and deletions write here as well.
    private var reads: [String: SensorTokenRead] = [:]
    /// Callbacks that wait for a read in progress, by normalized address. One store read answers all of them.
    private var waiting: [String: [(SensorTokenRead) -> Void]] = [:]
    /// Counts the saves and deletions. A read that started before a change is stale, so its callbacks ask again.
    private var generation: UInt64 = 0
    /// Counts the browse stops. A browse start that is still waiting for its token does nothing once this has moved.
    private var browseStops: UInt64 = 0
    /// Set by `stop`. Later calls do nothing, so no driver is created during shutdown.
    private var stopped = false

    /// The production service uses the Keychain and the Home Assistant driver. The tests pass fakes for both.
    init(submit: @escaping (String) -> Void,
         tokens: SensorTokenStoring = KeychainSensorTokenStore(),
         makeDriver: @escaping (@escaping (String) -> Void) -> SensorDriving = { (sink: @escaping (String) -> Void) -> SensorDriving in
             HaDriver(submit: sink)
         }) {
        self.submit = submit
        self.tokens = tokens
        self.makeDriver = makeDriver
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
    /// When the token has to be read first, the session opens only if no browse stop came in the meantime.
    func startBrowse(server: SensorServer) {
        guard !stopped else { return }
        let stopsBefore = browseStops
        withToken(url: server.url) { [weak self] read in
            guard let self, !self.stopped, self.browseStops == stopsBefore else { return }
            self.ensureDriver().browseStart(server: server, token: SensorService.token(of: read))
        }
    }

    /// Closes the browse session and forgets its entity list. A browse start that is still waiting for its token is
    /// cancelled as well.
    func browseStop() {
        browseStops += 1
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

    /// Works out the token state of a server for the page, from the cache or from one store read.
    func refreshTokenStatus(url: String) {
        guard !stopped else { return }
        withToken(url: url) { [weak self] read in
            self?.tokenStatus = SensorTokenStatus(key: url, state: SensorService.state(of: read))
        }
    }

    /// Stores the token of a server and sends the settings again, so a connection that uses it reconnects with it.
    /// Returns false, and changes nothing, when the store refuses the item.
    @discardableResult
    func saveToken(url: String, token: String) -> Bool {
        guard !stopped, tokens.save(token, url: url) else { return false }
        generation += 1
        reads[url] = .token(token)
        tokenStatus = SensorTokenStatus(key: url, state: .saved)
        sendConfiguration()
        return true
    }

    /// Deletes the stored token of a server. The driver gets the new settings with the next snapshot.
    func forgetToken(url: String) {
        tokens.delete(url: url)
        generation += 1
        reads[url] = .absent
        tokenStatus = SensorTokenStatus(key: url, state: .absent)
    }

    /// Erases the tokens that a change of the server leaves behind: the old address's, when the address changes or the
    /// server is removed (`newServer` nil). The rule is `SensorTokenStore.addressesToForget`.
    func forgetTokens(oldServer: SensorServer, newServer: SensorServer?) {
        for url in SensorTokenStore.addressesToForget(oldServer: oldServer, newServer: newServer) {
            forgetToken(url: url)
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

    /// The driver, created on first use by the factory the service was given.
    private func ensureDriver() -> SensorDriving {
        if let driver { return driver }
        let created = makeDriver(submit)
        driver = created
        return created
    }

    /// Calls `then` with the token state of a server address: at once when it is cached, otherwise after one store read.
    private func withToken(url: String, then: @escaping (SensorTokenRead) -> Void) {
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
        tokens.read(url: url) { [weak self] result in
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

    private static func token(of read: SensorTokenRead) -> String {
        if case .token(let value) = read { return value }
        return ""
    }

    private static func state(of read: SensorTokenRead) -> SensorTokenState {
        switch read {
        case .absent: return .absent
        case .token: return .saved
        case .unreadable: return .unreadable
        }
    }
}
