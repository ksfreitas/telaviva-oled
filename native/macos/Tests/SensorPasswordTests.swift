import Foundation

// The Keychain round trip of the Home Assistant access token, under a test service name that only this file uses, and the
// rule that picks the stored addresses to erase when a server changes. The test entries are removed at the end, and also
// before a failure stops the run. Nothing here prints a token.

/// The Keychain service of this run: unique, so an entry left by an earlier run never answers a test.
private let testService = "com.telaviva.oled.homeassistant.tests-\(UUID().uuidString)"
private let urlA = "http://192.168.1.10:8123"
private let urlB = "https://ha.local"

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
        entriesAreKeyedByAddress()
        lengthLimitHoldsInBytes()
        cleanUp()
        print("Sensor token tests passed")
    }

    /// Removes every entry this run may have written.
    static func cleanUp() {
        for url in [urlA, urlB] {
            _ = SensorPasswordStore.delete(url: url, service: testService)
        }
    }

    private static func read(_ url: String) -> SensorPasswordRead {
        SensorPasswordStore.readNow(url: url, service: testService)
    }

    private static func save(_ token: String, _ url: String) -> Bool {
        SensorPasswordStore.save(token, url: url, service: testService)
    }

    private static func delete(_ url: String) -> Bool {
        SensorPasswordStore.delete(url: url, service: testService)
    }

    /// Which stored addresses go when a server changes: the old address's, when the address changes or the server is
    /// removed. Switching the server on or off keeps the token.
    private static func addressesToForgetFollowTheServerChange() {
        let old = SensorServer(enabled: true, url: urlA)
        var disabled = old
        disabled.enabled = false
        var otherAddress = old
        otherAddress.url = urlB
        var cleared = old
        cleared.url = ""
        expect(SensorPasswordStore.addressesToForget(oldServer: old, newServer: disabled).isEmpty,
               "switching the server off keeps its token")
        expect(SensorPasswordStore.addressesToForget(oldServer: old, newServer: otherAddress) == [urlA],
               "a new address forgets the token of the old address")
        expect(SensorPasswordStore.addressesToForget(oldServer: old, newServer: cleared) == [urlA],
               "a cleared address forgets the token of the old address")
        expect(SensorPasswordStore.addressesToForget(oldServer: old, newServer: nil) == [urlA],
               "removing the server forgets its token")
        expect(SensorPasswordStore.addressesToForget(oldServer: .defaults, newServer: old).isEmpty,
               "a server without an address has no token to forget")
        expect(SensorPasswordStore.addressesToForget(oldServer: .defaults, newServer: nil).isEmpty,
               "removing a server without an address forgets nothing")
    }

    /// A token is saved, read, replaced, deleted, and deleting again still succeeds; an empty token removes the entry.
    private static func saveReadReplaceAndDeleteRoundTrip() {
        expect(read(urlA) == .absent, "there is no entry before the first save")
        expect(save("first", urlA), "the first token is saved")
        expect(read(urlA) == .password("first"), "the saved token is read back")
        expect(save("second", urlA), "a second save replaces the first")
        expect(read(urlA) == .password("second"), "the replacement is read back")
        expect(delete(urlA), "a stored entry is deleted")
        expect(read(urlA) == .absent, "the deleted entry is gone")
        expect(delete(urlA), "deleting an absent entry still reports success")
        expect(save("third", urlA), "a token is saved again after a delete")
        expect(save("", urlA), "an empty token is accepted and removes the entry")
        expect(read(urlA) == .absent, "an empty token leaves no entry")
    }

    /// The entry is keyed by the normalized address: another address has its own token.
    private static func entriesAreKeyedByAddress() {
        expect(save("plain", urlA), "a token is saved for the first address")
        expect(save("other", urlB), "a token is saved for another address")
        expect(read(urlA) == .password("plain"), "the first address reads its own token")
        expect(read(urlB) == .password("other"), "the second address reads its own token")
        expect(delete(urlA), "the first entry is deleted")
        expect(read(urlA) == .absent, "the deleted entry is gone")
        expect(read(urlB) == .password("other"), "deleting one address keeps the token of the other")
        _ = delete(urlB)
    }

    /// The limit is 2048 UTF-8 bytes. A longer token is refused and the stored one stays.
    private static func lengthLimitHoldsInBytes() {
        expect(SensorPasswordStore.maximumBytes == 2048, "the token limit is 2048 bytes")
        let limit = String(repeating: "a", count: SensorPasswordStore.maximumBytes)
        expect(save(limit, urlA), "a token of exactly 2048 bytes is kept")
        expect(read(urlA) == .password(limit), "the 2048-byte token reads back")
        expect(!save(limit + "a", urlA), "a token of 2049 bytes is refused")
        expect(read(urlA) == .password(limit), "a refused token leaves the stored one in place")
        let twoByteLimit = String(repeating: "é", count: 1_024)
        expect(save(twoByteLimit, urlA), "1024 two-byte letters, 2048 bytes, are kept")
        expect(!save(twoByteLimit + "é", urlA), "1025 two-byte letters, 2050 bytes, are refused")
        expect(read(urlA) == .password(twoByteLimit), "the stored token is the last one accepted")
        expect(delete(urlA), "the test entry is removed")
    }
}
