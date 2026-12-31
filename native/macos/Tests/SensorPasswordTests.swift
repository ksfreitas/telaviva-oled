import Foundation

// The Keychain round trip of the sensor passwords, under a test service name that only this file uses, and the rule that
// picks the stored addresses to erase when a server changes. The test entries are removed at the end, and also before a
// failure stops the run. Nothing here prints a password.

/// The Keychain service of this run: unique, so an entry left by an earlier run never answers a test.
private let testService = "com.telaviva.oled.mqtt.tests-\(UUID().uuidString)"
private let hostA = "192.168.1.10"
private let hostB = "broker.local"

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else {
        SensorPasswordTests.cleanUp()
        fatalError("SensorPasswordTests: \(message)")
    }
}

@main
private struct SensorPasswordTests {
    static func main() {
        addressesToForgetFollowTheServerChange()
        saveReadReplaceAndDeleteRoundTrip()
        entriesAreKeyedByHostAndPort()
        lengthLimitHoldsInBytes()
        cleanUp()
        print("Sensor password tests passed")
    }

    /// Removes every entry this run may have written.
    static func cleanUp() {
        for (host, port) in [(hostA, 1_883), (hostA, 8_883), (hostB, 1_883)] {
            _ = SensorPasswordStore.delete(host: host, port: port, service: testService)
        }
    }

    private static func read(_ host: String, _ port: Int) -> SensorPasswordRead {
        SensorPasswordStore.readNow(host: host, port: port, service: testService)
    }

    private static func save(_ password: String, _ host: String, _ port: Int) -> Bool {
        SensorPasswordStore.save(password, host: host, port: port, service: testService)
    }

    private static func delete(_ host: String, _ port: Int) -> Bool {
        SensorPasswordStore.delete(host: host, port: port, service: testService)
    }

    /// Which stored addresses go when a server changes: the old address's, when its address or port changes or the server
    /// is removed. A change of user name or TLS keeps the password.
    private static func addressesToForgetFollowTheServerChange() {
        let old = SensorServer(enabled: true, host: hostA, port: 1_883, username: "telaviva", tls: false)
        let oldAddress = [SensorPasswordAddress(host: hostA, port: 1_883)]
        var otherPort = old
        otherPort.port = 8_883
        var otherHost = old
        otherHost.host = hostB
        var clearedHost = old
        clearedHost.host = ""
        var otherUserAndTLS = old
        otherUserAndTLS.username = "someone-else"
        otherUserAndTLS.tls = true
        expect(SensorPasswordStore.addressesToForget(oldServer: old, newServer: otherUserAndTLS).isEmpty,
               "a change of user name or TLS keeps the password")
        expect(SensorPasswordStore.addressesToForget(oldServer: old, newServer: otherPort) == oldAddress,
               "a new port forgets the password of the old address")
        expect(SensorPasswordStore.addressesToForget(oldServer: old, newServer: otherHost) == oldAddress,
               "a new host forgets the password of the old address")
        expect(SensorPasswordStore.addressesToForget(oldServer: old, newServer: clearedHost) == oldAddress,
               "a cleared host forgets the password of the old address")
        expect(SensorPasswordStore.addressesToForget(oldServer: old, newServer: nil) == oldAddress,
               "removing the server forgets its password")
        expect(SensorPasswordStore.addressesToForget(oldServer: .defaults, newServer: old).isEmpty,
               "a server without an address has no password to forget")
        expect(SensorPasswordStore.addressesToForget(oldServer: .defaults, newServer: nil).isEmpty,
               "removing a server without an address forgets nothing")
    }

    /// A password is saved, read, replaced, deleted, and deleting again still succeeds; an empty password removes the entry.
    private static func saveReadReplaceAndDeleteRoundTrip() {
        expect(read(hostA, 1_883) == .absent, "there is no entry before the first save")
        expect(save("first", hostA, 1_883), "the first password is saved")
        expect(read(hostA, 1_883) == .password("first"), "the saved password is read back")
        expect(save("second", hostA, 1_883), "a second save replaces the first")
        expect(read(hostA, 1_883) == .password("second"), "the replacement is read back")
        expect(delete(hostA, 1_883), "a stored entry is deleted")
        expect(read(hostA, 1_883) == .absent, "the deleted entry is gone")
        expect(delete(hostA, 1_883), "deleting an absent entry still reports success")
        expect(save("third", hostA, 1_883), "a password is saved again after a delete")
        expect(save("", hostA, 1_883), "an empty password is accepted and removes the entry")
        expect(read(hostA, 1_883) == .absent, "an empty password leaves no entry")
    }

    /// The entry is keyed by host and port: another port or host has its own password.
    private static func entriesAreKeyedByHostAndPort() {
        expect(save("plain", hostA, 1_883), "a password is saved for the plain port")
        expect(save("tls", hostA, 8_883), "a password is saved for the TLS port")
        expect(save("other", hostB, 1_883), "a password is saved for another host")
        expect(read(hostA, 1_883) == .password("plain"), "the plain port reads its own password")
        expect(read(hostA, 8_883) == .password("tls"), "the TLS port reads its own password")
        expect(read(hostB, 1_883) == .password("other"), "another host reads its own password")
        expect(delete(hostA, 8_883), "the TLS entry is deleted")
        expect(read(hostA, 8_883) == .absent, "the deleted TLS entry is gone")
        expect(read(hostA, 1_883) == .password("plain"), "deleting one port keeps the password of the other")
        _ = delete(hostA, 1_883)
        _ = delete(hostB, 1_883)
    }

    /// The limit is 512 UTF-8 bytes. A longer password is refused and the stored one stays.
    private static func lengthLimitHoldsInBytes() {
        let limit = String(repeating: "a", count: SensorPasswordStore.maximumBytes)
        expect(save(limit, hostA, 1_883), "a password of exactly 512 bytes is kept")
        expect(read(hostA, 1_883) == .password(limit), "the 512-byte password reads back")
        expect(!save(limit + "a", hostA, 1_883), "a password of 513 bytes is refused")
        expect(read(hostA, 1_883) == .password(limit), "a refused password leaves the stored one in place")
        let twoByteLimit = String(repeating: "é", count: 256)
        expect(save(twoByteLimit, hostA, 1_883), "256 two-byte letters, 512 bytes, are kept")
        expect(!save(twoByteLimit + "é", hostA, 1_883), "257 two-byte letters, 514 bytes, are refused")
        expect(read(hostA, 1_883) == .password(twoByteLimit), "the stored password is the last one accepted")
        expect(delete(hostA, 1_883), "the test entry is removed")
    }
}
