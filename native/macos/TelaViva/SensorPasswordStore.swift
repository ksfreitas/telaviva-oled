import Foundation
import Security

/// The MQTT password, kept in the Keychain as a generic password. The entry is keyed by the server address, so a
/// password is never offered to another server after the address changes. Nothing here logs the password.
enum SensorPasswordStore {
    static let service = "com.telaviva.oled.mqtt"
    /// The longest password the store keeps, in UTF-8 bytes.
    static let maximumBytes = 512

    /// The Keychain account of one server address: `<host>:<port>`.
    static func account(host: String, port: Int) -> String {
        "\(host):\(port)"
    }

    /// The query that selects the entry of one server address.
    private static func query(host: String, port: Int) -> [String: Any] {
        [kSecClass as String: kSecClassGenericPassword,
         kSecAttrService as String: service,
         kSecAttrAccount as String: account(host: host, port: port)]
    }

    /// Stores `password` for this address, replacing any earlier one. An empty password removes the entry. Returns
    /// false, and stores nothing, when the password is longer than 512 bytes or the Keychain refuses the write.
    @discardableResult
    static func save(_ password: String, host: String, port: Int) -> Bool {
        let bytes = Data(password.utf8)
        guard bytes.count <= maximumBytes else { return false }
        guard !password.isEmpty else { return delete(host: host, port: port) }
        _ = SecItemDelete(query(host: host, port: port) as CFDictionary)
        var attributes = query(host: host, port: port)
        attributes[kSecValueData as String] = bytes
        return SecItemAdd(attributes as CFDictionary, nil) == errSecSuccess
    }

    /// Removes the entry of this address. Returns true when no entry is left, including when there was none.
    @discardableResult
    static func delete(host: String, port: Int) -> Bool {
        let status = SecItemDelete(query(host: host, port: port) as CFDictionary)
        return status == errSecSuccess || status == errSecItemNotFound
    }

    /// Reads the entry of this address without blocking the caller. `completion` runs on the main queue with what the
    /// Keychain holds: no entry, the password, or an entry that cannot be read (the Keychain refuses or fails, or the
    /// stored value is not valid text of at most 512 bytes).
    static func read(host: String, port: Int, completion: @escaping (SensorPasswordRead) -> Void) {
        var request = query(host: host, port: port)
        request[kSecReturnData as String] = true
        request[kSecMatchLimit as String] = kSecMatchLimitOne
        DispatchQueue.global(qos: .userInitiated).async {
            var item: CFTypeRef?
            let status = SecItemCopyMatching(request as CFDictionary, &item)
            let result: SensorPasswordRead
            if status == errSecItemNotFound {
                result = .absent
            } else if status == errSecSuccess, let data = item as? Data,
                      data.count <= SensorPasswordStore.maximumBytes,
                      let password = String(data: data, encoding: .utf8) {
                result = .password(password)
            } else {
                result = .unreadable
            }
            DispatchQueue.main.async { completion(result) }
        }
    }

    /// Reads the entry of this address without blocking the caller. `completion` runs on the main queue with the
    /// password, or nil when there is no entry or it cannot be read. See `read` for the difference.
    static func load(host: String, port: Int, completion: @escaping (String?) -> Void) {
        read(host: host, port: port) { result in
            if case .password(let password) = result {
                completion(password)
            } else {
                completion(nil)
            }
        }
    }
}

/// What the Keychain holds for one server address.
enum SensorPasswordRead: Equatable {
    /// No entry for the address.
    case absent
    /// The stored password.
    case password(String)
    /// An entry exists but cannot be read, so the user has to enter the password again.
    case unreadable
}
