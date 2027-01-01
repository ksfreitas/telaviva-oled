import Foundation

// SensorService's token rules: a token goes only with the address it was saved for, a change of the address or the removal
// of the server deletes the old entry, a save during a pending read sends the new token, and a browse stopped while its token
// is read does not start. The token store and the driver are fakes, so nothing touches the Keychain or a socket.

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else { fatalError("SensorServiceTests: \(message)") }
}

private let serverA = "http://192.168.1.10:8123"
private let serverB = "https://ha.local"
private let tokenA = "token-for-a"

/// An in-memory token store. With `deferReads` set, a read keeps the answer it had when it was asked, and the test
/// releases it with `answerReads`, so a read can be stale by the time it completes.
private final class FakeTokenStore: SensorTokenStoring {
    var entries: [String: String] = [:]
    var readURLs: [String] = []
    var deletedURLs: [String] = []
    var deferReads = false
    private var held: [(completion: (SensorTokenRead) -> Void, answer: SensorTokenRead)] = []

    func read(url: String, completion: @escaping (SensorTokenRead) -> Void) {
        readURLs.append(url)
        let answer = current(url)
        if deferReads {
            held.append((completion: completion, answer: answer))
        } else {
            completion(answer)
        }
    }

    /// Releases every held read with the answer it had when it was asked.
    func answerReads() {
        let pending = held
        held = []
        for item in pending {
            item.completion(item.answer)
        }
    }

    func save(_ token: String, url: String) -> Bool {
        entries[url] = token
        return true
    }

    func delete(url: String) {
        entries[url] = nil
        deletedURLs.append(url)
    }

    private func current(_ url: String) -> SensorTokenRead {
        guard let token = entries[url] else { return .absent }
        return .token(token)
    }
}

/// Records what the service asks of the driver, in order.
private final class FakeDriver: SensorDriving {
    var configures: [(server: SensorServer, token: String)] = []
    var browseStarts: [(server: SensorServer, token: String)] = []

    func configure(server: SensorServer, token: String, items: [SensorItem]) {
        configures.append((server: server, token: token))
    }

    func setSensorTick(afterMs: Int?) {}

    func browseStart(server: SensorServer, token: String) {
        browseStarts.append((server: server, token: token))
    }

    func browseStop() {}

    func browseList(completion: @escaping (SensorBrowseResult?) -> Void) {
        completion(nil)
    }

    func suspend() {}

    func resume() {}

    func shutdown() {}
}

/// Settings with one sensor and the given server: the sensor list is not empty, so the service does create a driver.
private func settings(url: String, enabled: Bool = true) -> SensorSettings {
    var result = SensorSettings.defaults
    result.server = SensorServer(enabled: enabled, url: url)
    result.items = [SensorItem(id: "s-1f3a", name: "Office", kind: .numeric, entityID: "sensor.office_illuminance")]
    return result
}

/// A service wired to a fresh store and driver. The factory hands out the same fake driver every time.
private func makeService() -> (service: SensorService, tokens: FakeTokenStore, driver: FakeDriver) {
    let tokens = FakeTokenStore()
    let driver = FakeDriver()
    let service = SensorService(submit: { _ in }, tokens: tokens, makeDriver: { _ in driver })
    return (service: service, tokens: tokens, driver: driver)
}

@main
private struct SensorServiceTests {
    static func main() {
        configureCarriesTheTokenOfTheSavedAddress()
        aDisabledServerIsConfiguredWithoutAToken()
        theTokenOfOneAddressIsNotSentToAnother()
        changingTheAddressDeletesTheOldToken()
        switchingTheServerOffKeepsTheToken()
        savingDuringAPendingReadSendsTheNewToken()
        browseStopDuringATokenReadStartsNoBrowse()
        browseWithoutStopUsesTheSavedToken()
        print("Sensor service tests passed")
    }

    /// The token of the saved address goes with that address in the configuration.
    private static func configureCarriesTheTokenOfTheSavedAddress() {
        let h = makeService()
        h.service.saveToken(url: serverA, token: tokenA)
        h.service.publish(sensors: settings(url: serverA), nextTickMs: nil)
        expect(h.driver.configures.last?.token == tokenA, "the saved token goes with its address")
        expect(h.driver.configures.last?.server.url == serverA, "the configuration names the saved address")
    }

    /// A server that is switched off is configured with an empty token, and no token is read for it.
    private static func aDisabledServerIsConfiguredWithoutAToken() {
        let h = makeService()
        h.service.saveToken(url: serverA, token: tokenA)
        h.service.publish(sensors: settings(url: serverA, enabled: false), nextTickMs: nil)
        expect(h.driver.configures.last?.token == "", "a disabled server is configured with no token")
    }

    /// With the token of A saved and the server moved to B, B is configured with an empty token and A's token is not read.
    private static func theTokenOfOneAddressIsNotSentToAnother() {
        let h = makeService()
        h.service.saveToken(url: serverA, token: tokenA)
        h.service.publish(sensors: settings(url: serverA), nextTickMs: nil)
        h.service.publish(sensors: settings(url: serverB), nextTickMs: nil)
        expect(h.driver.configures.last?.server.url == serverB && h.driver.configures.last?.token == "",
               "the new address is configured with an empty token")
        expect(!h.tokens.readURLs.contains(serverA), "the token of the old address is not read for the new one")
    }

    /// When the address changes, the token of the old address is deleted. A server that is removed deletes it too.
    private static func changingTheAddressDeletesTheOldToken() {
        let h = makeService()
        h.service.saveToken(url: serverA, token: tokenA)
        let old = SensorServer(enabled: true, url: serverA)
        h.service.forgetTokens(oldServer: old, newServer: SensorServer(enabled: true, url: serverB))
        expect(h.tokens.deletedURLs == [serverA], "changing the address deletes the old address's token")
        expect(h.tokens.entries[serverA] == nil, "the old entry is gone")

        h.service.saveToken(url: serverA, token: tokenA)
        h.service.forgetTokens(oldServer: old, newServer: nil)
        expect(h.tokens.deletedURLs == [serverA, serverA], "removing the server deletes its token")
    }

    /// Switching the server on or off keeps its token, so nothing is deleted.
    private static func switchingTheServerOffKeepsTheToken() {
        let h = makeService()
        h.service.saveToken(url: serverA, token: tokenA)
        var disabled = SensorServer(enabled: true, url: serverA)
        disabled.enabled = false
        h.service.forgetTokens(oldServer: SensorServer(enabled: true, url: serverA), newServer: disabled)
        expect(h.tokens.deletedURLs.isEmpty, "switching the server off keeps the token")
    }

    /// A token saved while the configuration waits for a read is sent at once. The stale read that completes afterwards
    /// does not send an empty token in its place.
    private static func savingDuringAPendingReadSendsTheNewToken() {
        let h = makeService()
        h.tokens.deferReads = true
        h.service.publish(sensors: settings(url: serverA), nextTickMs: nil)
        expect(h.driver.configures.isEmpty, "nothing is configured while the token is still being read")
        h.service.saveToken(url: serverA, token: "new-token")
        expect(h.driver.configures.last?.token == "new-token", "the saved token is sent at once")
        h.tokens.answerReads()
        expect(!h.driver.configures.contains { $0.token.isEmpty }, "the stale read never sends an empty token")
        expect(h.driver.configures.last?.token == "new-token", "the latest configuration keeps the new token")
    }

    /// A browse stopped while its token is still being read does not start when the read completes.
    private static func browseStopDuringATokenReadStartsNoBrowse() {
        let h = makeService()
        // The token is only in the store, not in the service's cache, so the browse has to wait for a read.
        h.tokens.entries[serverA] = tokenA
        h.tokens.deferReads = true
        h.service.startBrowse(server: SensorServer(enabled: true, url: serverA))
        h.service.browseStop()
        h.tokens.answerReads()
        expect(h.driver.browseStarts.isEmpty, "a browse stopped during the token read does not start")
    }

    /// A browse started without a stop opens with the saved token of its address.
    private static func browseWithoutStopUsesTheSavedToken() {
        let h = makeService()
        h.service.saveToken(url: serverA, token: tokenA)
        h.service.startBrowse(server: SensorServer(enabled: true, url: serverA))
        expect(h.driver.browseStarts.count == 1, "a browse starts once")
        expect(h.driver.browseStarts.first?.token == tokenA, "the browse carries the saved token of its address")
    }
}
