import Foundation
import Security

/// The Home Assistant access token, kept in the Keychain as a generic password. The entry is keyed by the normalized
/// server address, so a token is never offered to another server after the address changes. Nothing here logs the
/// token or the address. The names keep "password", from the first version of the sensor sources.
enum SensorPasswordStore {
    static let service = "com.telaviva.oled.homeassistant"
    /// The longest token the store keeps, in UTF-8 bytes.
    static let maximumBytes = 2048

    /// The query that selects the entry of one normalized address. `service` is the Keychain service; the tests pass their own.
    private static func query(url: String, service: String) -> [String: Any] {
        [kSecClass as String: kSecClassGenericPassword,
         kSecAttrService as String: service,
         kSecAttrAccount as String: url]
    }

    /// Stores `token` for this address, replacing any earlier one. An empty token removes the entry. Returns false, and
    /// leaves the Keychain as it was, when the token is longer than 2048 bytes or the Keychain refuses the write. An
    /// existing entry is updated in place; a new entry is added only when there is none, so a failed write never takes
    /// away a token that was stored before.
    @discardableResult
    static func save(_ token: String, url: String, service: String = SensorPasswordStore.service) -> Bool {
        let bytes = Data(token.utf8)
        guard bytes.count <= maximumBytes else { return false }
        guard !token.isEmpty else { return delete(url: url, service: service) }
        let update: [String: Any] = [kSecValueData as String: bytes]
        let updateStatus = SecItemUpdate(query(url: url, service: service) as CFDictionary, update as CFDictionary)
        if updateStatus == errSecSuccess {
            return true
        }
        guard updateStatus == errSecItemNotFound else { return false }
        var attributes = query(url: url, service: service)
        attributes[kSecValueData as String] = bytes
        return SecItemAdd(attributes as CFDictionary, nil) == errSecSuccess
    }

    /// Removes the entry of this address. Returns true when no entry is left, including when there was none.
    @discardableResult
    static func delete(url: String, service: String = SensorPasswordStore.service) -> Bool {
        let status = SecItemDelete(query(url: url, service: service) as CFDictionary)
        return status == errSecSuccess || status == errSecItemNotFound
    }

    /// Reads the entry of this address on the calling thread. See `read` for what the result can be.
    static func readNow(url: String, service: String = SensorPasswordStore.service) -> SensorPasswordRead {
        var request = query(url: url, service: service)
        request[kSecReturnData as String] = true
        request[kSecMatchLimit as String] = kSecMatchLimitOne
        var item: CFTypeRef?
        let status = SecItemCopyMatching(request as CFDictionary, &item)
        if status == errSecItemNotFound {
            return .absent
        }
        guard status == errSecSuccess, let data = item as? Data, data.count <= maximumBytes,
              let token = String(data: data, encoding: .utf8) else {
            return .unreadable
        }
        return .password(token)
    }

    /// Reads the entry of this address without blocking the caller. `completion` runs on the main queue with what the
    /// Keychain holds: no entry, the token, or an entry that cannot be read (the Keychain refuses or fails, or the stored
    /// value is not valid text of at most 2048 bytes).
    static func read(url: String, completion: @escaping (SensorPasswordRead) -> Void) {
        DispatchQueue.global(qos: .userInitiated).async {
            let result = readNow(url: url)
            DispatchQueue.main.async { completion(result) }
        }
    }

    /// The addresses whose stored token must be erased when the server changes from `oldServer` to `newServer`: the old
    /// address, when the address changes, and when the server is removed (`newServer` is nil). An old server without an
    /// address has no token to erase. Pure: nothing here touches the Keychain.
    static func addressesToForget(oldServer: SensorServer, newServer: SensorServer?) -> [String] {
        guard !oldServer.url.isEmpty else { return [] }
        let changed = newServer.map { $0.url != oldServer.url } ?? true
        return changed ? [oldServer.url] : []
    }
}

/// What the Keychain holds for one server address.
enum SensorPasswordRead: Equatable {
    /// No entry for the address.
    case absent
    /// The stored access token.
    case password(String)
    /// An entry exists but cannot be read, so the user has to enter the token again.
    case unreadable
}
