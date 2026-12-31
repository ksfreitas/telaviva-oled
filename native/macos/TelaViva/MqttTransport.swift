import Foundation
import Network
import Security

/// The socket side of the MQTT connections. The driver names every connection with the core's id, and the transport
/// reports events only for the connections it still holds. Callbacks may run on any queue.
protocol MqttTransport: AnyObject {
    /// The socket, and TLS when used, is ready.
    var onOpened: ((UInt64) -> Void)? { get set }
    /// Bytes received on the connection. Never empty.
    var onReceived: ((UInt64, Data) -> Void)? { get set }
    /// The connection ended. `code` is a transport code of contracts.md, or nil for a clean end of stream.
    var onClosed: ((UInt64, String?) -> Void)? { get set }

    /// Starts a connection: TCP, or TLS with the system's certificate checks when `tls` is set.
    func open(connection: UInt64, host: String, port: Int, tls: Bool)
    /// Sends bytes on an open connection. Ignored for an unknown connection.
    func send(connection: UInt64, data: Data)
    /// Cancels a connection. No callback follows for it.
    func close(connection: UInt64)
}

/// The `NWConnection` adapter of `MqttTransport`. All connection state lives on one serial queue.
final class NetworkMqttTransport: MqttTransport {
    var onOpened: ((UInt64) -> Void)?
    var onReceived: ((UInt64, Data) -> Void)?
    var onClosed: ((UInt64, String?) -> Void)?

    private let queue = DispatchQueue(label: "com.telaviva.mqtt-transport")
    /// The live connections by the core's id. Touched only on `queue`.
    private var connections: [UInt64: NWConnection] = [:]

    func open(connection: UInt64, host: String, port: Int, tls: Bool) {
        queue.async { [weak self] in
            self?.start(connection: connection, host: host, port: port, tls: tls)
        }
    }

    func send(connection: UInt64, data: Data) {
        queue.async { [weak self] in
            guard let self, let nwConnection = self.connections[connection] else { return }
            nwConnection.send(content: data, completion: .contentProcessed({ _ in }))
        }
    }

    func close(connection: UInt64) {
        queue.async { [weak self] in
            guard let self, let nwConnection = self.connections.removeValue(forKey: connection) else { return }
            nwConnection.stateUpdateHandler = nil
            nwConnection.cancel()
        }
    }

    /// Runs on `queue`. A port the endpoint cannot hold ends the attempt at once.
    private func start(connection id: UInt64, host: String, port: Int, tls: Bool) {
        guard let portValue = UInt16(exactly: port), let endpointPort = NWEndpoint.Port(rawValue: portValue) else {
            onClosed?(id, "unreachable")
            return
        }
        let parameters = tls ? NetworkMqttTransport.tlsParameters() : NWParameters.tcp
        let nwConnection = NWConnection(host: NWEndpoint.Host(host), port: endpointPort, using: parameters)
        connections[id] = nwConnection
        nwConnection.stateUpdateHandler = { [weak self, weak nwConnection] state in
            guard let self, let nwConnection else { return }
            self.handleState(state, connection: nwConnection, id: id)
        }
        nwConnection.start(queue: queue)
    }

    /// TLS parameters with the system's certificate checks and a minimum protocol version of TLS 1.2, so an older version
    /// is never negotiated. Certificate checks are not relaxed.
    static func tlsParameters() -> NWParameters {
        let tlsOptions = NWProtocolTLS.Options()
        sec_protocol_options_set_min_tls_protocol_version(tlsOptions.securityProtocolOptions, .TLSv12)
        return NWParameters(tls: tlsOptions, tcp: NWProtocolTCP.Options())
    }

    /// Runs on `queue`. A connection that is waiting or has failed ends its attempt with the mapped code.
    private func handleState(_ state: NWConnection.State, connection: NWConnection, id: UInt64) {
        guard connections[id] === connection else { return }
        switch state {
        case .ready:
            onOpened?(id)
            receiveNext(connection: connection, id: id)
        case .waiting(let error):
            finish(id: id, code: NetworkMqttTransport.failureCode(error, path: connection.currentPath))
        case .failed(let error):
            finish(id: id, code: NetworkMqttTransport.failureCode(error, path: connection.currentPath))
        case .cancelled:
            finish(id: id, code: nil)
        default:
            break
        }
    }

    /// Runs on `queue`. Reads one chunk, reports it, and reads the next. A failure or an end of stream finishes the
    /// connection.
    private func receiveNext(connection: NWConnection, id: UInt64) {
        connection.receive(minimumIncompleteLength: 1, maximumLength: 65_536) { [weak self, weak connection] content, _, isComplete, error in
            guard let self, let connection else { return }
            self.handleReceive(connection: connection, id: id, content: content, isComplete: isComplete, error: error)
        }
    }

    /// Runs on `queue`.
    private func handleReceive(connection: NWConnection, id: UInt64, content: Data?, isComplete: Bool, error: NWError?) {
        guard connections[id] === connection else { return }
        if let content, !content.isEmpty {
            onReceived?(id, content)
        }
        if let error {
            finish(id: id, code: NetworkMqttTransport.failureCode(error, path: connection.currentPath))
        } else if isComplete {
            finish(id: id, code: nil)
        } else {
            receiveNext(connection: connection, id: id)
        }
    }

    /// Removes a connection that ended by itself, cancels it, and reports it. Runs on `queue`.
    private func finish(id: UInt64, code: String?) {
        guard let nwConnection = connections.removeValue(forKey: id) else { return }
        nwConnection.stateUpdateHandler = nil
        nwConnection.cancel()
        onClosed?(id, code)
    }

    /// Maps a failure to the transport code of contracts.md. A path that is unsatisfied because local network access
    /// is denied is `local_network_denied` whatever the error says. Name resolution is `host_not_found`, TLS failures
    /// go to `tlsCode`, and everything else (refused, no route, timeout) is `unreachable`.
    static func failureCode(_ error: NWError, path: NWPath?) -> String {
        if isLocalNetworkDenied(path) {
            return "local_network_denied"
        }
        switch error {
        case .dns:
            return "host_not_found"
        case .tls(let status):
            return tlsCode(status)
        case .posix:
            return "unreachable"
        @unknown default:
            return "unreachable"
        }
    }

    /// `local_network_denied` is a macOS 15 reason, so the check is available only there.
    private static func isLocalNetworkDenied(_ path: NWPath?) -> Bool {
        guard #available(macOS 15.0, *), let path = path else { return false }
        return path.unsatisfiedReason == .localNetworkDenied
    }

    /// Certificate trust failures (untrusted, unknown root, expired, not yet valid, bad certificate, or another name)
    /// are `tls_untrusted`. Any other TLS failure is `tls_failed`.
    private static func tlsCode(_ status: OSStatus) -> String {
        switch status {
        case errSSLXCertChainInvalid, errSSLBadCert, errSSLUnknownRootCert, errSSLNoRootCert,
             errSSLCertExpired, errSSLCertNotYetValid,
             -9843 /* errSSLHostNameMismatch: the value is not checked against the SDK header */:
            return "tls_untrusted"
        default:
            return "tls_failed"
        }
    }
}
