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

    /// The query that selects the entry of one server address. `service` is the Keychain service; the tests pass their own.
    private static func query(host: String, port: Int, service: String) -> [String: Any] {
        [kSecClass as String: kSecClassGenericPassword,
         kSecAttrService as String: service,
         kSecAttrAccount as String: account(host: host, port: port)]
    }

    /// Stores `password` for this address, replacing any earlier one. An empty password removes the entry. Returns
    /// false, and leaves the Keychain as it was, when the password is longer than 512 bytes or the Keychain refuses the
    /// write. An existing entry is updated in place; a new entry is added only when there is none, so a failed write
    /// never takes away a password that was stored before.
    @discardableResult
    static func save(_ password: String, host: String, port: Int, service: String = SensorPasswordStore.service) -> Bool {
        let bytes = Data(password.utf8)
        guard bytes.count <= maximumBytes else { return false }
        guard !password.isEmpty else { return delete(host: host, port: port, service: service) }
        let update: [String: Any] = [kSecValueData as String: bytes]
        let updateStatus = SecItemUpdate(query(host: host, port: port, service: service) as CFDictionary,
                                         update as CFDictionary)
        if updateStatus == errSecSuccess {
            return true
        }
        guard updateStatus == errSecItemNotFound else { return false }
        var attributes = query(host: host, port: port, service: service)
        attributes[kSecValueData as String] = bytes
        return SecItemAdd(attributes as CFDictionary, nil) == errSecSuccess
    }

    /// Removes the entry of this address. Returns true when no entry is left, including when there was none.
    @discardableResult
    static func delete(host: String, port: Int, service: String = SensorPasswordStore.service) -> Bool {
        let status = SecItemDelete(query(host: host, port: port, service: service) as CFDictionary)
        return status == errSecSuccess || status == errSecItemNotFound
    }

    /// Reads the entry of this address on the calling thread. See `read` for what the result can be.
    static func readNow(host: String, port: Int, service: String = SensorPasswordStore.service) -> SensorPasswordRead {
        var request = query(host: host, port: port, service: service)
        request[kSecReturnData as String] = true
        request[kSecMatchLimit as String] = kSecMatchLimitOne
        var item: CFTypeRef?
        let status = SecItemCopyMatching(request as CFDictionary, &item)
        if status == errSecItemNotFound {
            return .absent
        }
        guard status == errSecSuccess, let data = item as? Data, data.count <= maximumBytes,
              let password = String(data: data, encoding: .utf8) else {
            return .unreadable
        }
        return .password(password)
    }

    /// Reads the entry of this address without blocking the caller. `completion` runs on the main queue with what the
    /// Keychain holds: no entry, the password, or an entry that cannot be read (the Keychain refuses or fails, or the
    /// stored value is not valid text of at most 512 bytes).
    static func read(host: String, port: Int, completion: @escaping (SensorPasswordRead) -> Void) {
        DispatchQueue.global(qos: .userInitiated).async {
            let result = readNow(host: host, port: port)
            DispatchQueue.main.async { completion(result) }
        }
    }

    /// The addresses whose stored password must be erased when the server changes from `oldServer` to `newServer`. The
    /// old address's password goes when its address or port changes, and when the server is removed (`newServer` is
    /// nil). An old server without an address has no password to erase. Pure: nothing here touches the Keychain.
    static func addressesToForget(oldServer: SensorServer, newServer: SensorServer?) -> [SensorPasswordAddress] {
        guard !oldServer.host.isEmpty else { return [] }
        let changed = newServer.map { $0.host != oldServer.host || $0.port != oldServer.port } ?? true
        return changed ? [SensorPasswordAddress(host: oldServer.host, port: oldServer.port)] : []
    }
}

/// One server address whose Keychain entry belongs to the sensors: the host and port of an MQTT server.
struct SensorPasswordAddress: Equatable {
    let host: String
    let port: Int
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
