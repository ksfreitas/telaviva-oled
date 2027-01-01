import Foundation
import Network
import Security

/// The socket side of the Home Assistant connections. Each connection is a WebSocket: the driver names it with the
/// core's id, and the transport reports events only for the connections it still holds. Callbacks may run on any queue.
protocol HaTransport: AnyObject {
    /// The WebSocket is open: the socket, TLS when used, and the WebSocket handshake are complete.
    var onOpened: ((UInt64) -> Void)? { get set }
    /// One complete message received on the connection. A text message arrives as its UTF-8 bytes, possibly empty.
    var onReceived: ((UInt64, Data) -> Void)? { get set }
    /// The connection ended. `code` is a transport code of contracts.md, or nil for a clean close.
    var onClosed: ((UInt64, String?) -> Void)? { get set }

    /// Starts a WebSocket to `url`: plain TCP for `ws`, TLS with the system's certificate checks for `wss`.
    func open(connection: UInt64, url: String)
    /// Sends one text message on an open connection. Ignored for an unknown connection.
    func send(connection: UInt64, text: String)
    /// Cancels a connection. No callback follows for it.
    func close(connection: UInt64)
}

/// The `NWConnection` adapter of `HaTransport`, with `NWProtocolWebSocket` on top. All connection state lives on one
/// serial queue.
final class NetworkHaTransport: HaTransport {
    var onOpened: ((UInt64) -> Void)?
    var onReceived: ((UInt64, Data) -> Void)?
    var onClosed: ((UInt64, String?) -> Void)?

    private let queue = DispatchQueue(label: "com.telaviva.ha-transport")
    /// The live connections by the core's id. Touched only on `queue`.
    private var connections: [UInt64: NWConnection] = [:]
    /// The connections whose WebSocket has opened. Touched only on `queue`.
    private var openIDs = Set<UInt64>()

    func open(connection: UInt64, url: String) {
        queue.async { [weak self] in
            self?.start(connection: connection, url: url)
        }
    }

    func send(connection: UInt64, text: String) {
        queue.async { [weak self] in
            guard let self, let nwConnection = self.connections[connection] else { return }
            let metadata = NWProtocolWebSocket.Metadata(opcode: .text)
            let context = NWConnection.ContentContext(identifier: "text", metadata: [metadata])
            nwConnection.send(content: Data(text.utf8), contentContext: context, isComplete: true,
                              completion: .contentProcessed({ _ in }))
        }
    }

    func close(connection: UInt64) {
        queue.async { [weak self] in
            guard let self else { return }
            self.openIDs.remove(connection)
            guard let nwConnection = self.connections.removeValue(forKey: connection) else { return }
            nwConnection.stateUpdateHandler = nil
            nwConnection.cancel()
        }
    }

    /// Runs on `queue`. A URL that is not a ws or wss address ends the attempt at once.
    private func start(connection id: UInt64, url: String) {
        guard let address = URL(string: url), let scheme = address.scheme?.lowercased(),
              scheme == "ws" || scheme == "wss" else {
            onClosed?(id, "unreachable")
            return
        }
        let parameters = NetworkHaTransport.parameters(secure: scheme == "wss")
        let nwConnection = NWConnection(to: .url(address), using: parameters)
        connections[id] = nwConnection
        nwConnection.stateUpdateHandler = { [weak self, weak nwConnection] state in
            guard let self, let nwConnection else { return }
            self.handleState(state, connection: nwConnection, id: id)
        }
        nwConnection.start(queue: queue)
    }

    /// The parameters of one WebSocket: plain TCP for `ws`, or TLS for `wss`. The WebSocket protocol is the first
    /// application protocol of the stack, so the handshake uses the URL's path. Pings are answered by the framer, and a
    /// message above 16 MiB is refused by it.
    static func parameters(secure: Bool) -> NWParameters {
        let parameters = secure ? tlsParameters() : NWParameters.tcp
        let webSocket = NWProtocolWebSocket.Options()
        webSocket.autoReplyPing = true
        webSocket.maximumMessageSize = HaBridge.maximumMessageBytes
        parameters.defaultProtocolStack.applicationProtocols.insert(webSocket, at: 0)
        return parameters
    }

    /// TLS parameters with the system's certificate checks and a minimum protocol version of TLS 1.2, so an older version
    /// is never negotiated. Certificate checks are not relaxed.
    private static func tlsParameters() -> NWParameters {
        let tlsOptions = NWProtocolTLS.Options()
        sec_protocol_options_set_min_tls_protocol_version(tlsOptions.securityProtocolOptions, .TLSv12)
        return NWParameters(tls: tlsOptions, tcp: NWProtocolTCP.Options())
    }

    /// Runs on `queue`. A connection that is ready starts receiving; one that is waiting or has failed ends its attempt
    /// with the mapped code.
    private func handleState(_ state: NWConnection.State, connection: NWConnection, id: UInt64) {
        guard connections[id] === connection else { return }
        switch state {
        case .ready:
            openIDs.insert(id)
            onOpened?(id)
            receiveNext(connection: connection, id: id)
        case .waiting(let error):
            finish(id: id, code: NetworkHaTransport.failureCode(error, path: connection.currentPath))
        case .failed(let error):
            finish(id: id, code: NetworkHaTransport.failureCode(error, path: connection.currentPath))
        case .cancelled:
            finish(id: id, code: nil)
        default:
            break
        }
    }

    /// Runs on `queue`. Receives one complete message, then the next one.
    private func receiveNext(connection: NWConnection, id: UInt64) {
        connection.receiveMessage { [weak self, weak connection] content, context, _, error in
            guard let self, let connection else { return }
            self.handleMessage(connection: connection, id: id, content: content, context: context, error: error)
        }
    }

    /// Runs on `queue`. A close frame ends the connection, and a text or binary message is passed on. Other frames are
    /// read past, and the framer has already answered the pings.
    private func handleMessage(connection: NWConnection, id: UInt64, content: Data?,
                               context: NWConnection.ContentContext?, error: NWError?) {
        guard connections[id] === connection else { return }
        if let error {
            finish(id: id, code: NetworkHaTransport.failureCode(error, path: connection.currentPath))
            return
        }
        let metadata = context?.protocolMetadata(definition: NWProtocolWebSocket.definition) as? NWProtocolWebSocket.Metadata
        switch metadata?.opcode {
        case .close?:
            finish(id: id, code: nil)
        case .text?, .binary?:
            onReceived?(id, content ?? Data())
            receiveNext(connection: connection, id: id)
        default:
            // No content and no metadata means the peer ended the stream without a close frame. Reading on would only
            // get the same answer again, so the connection ends here as closed.
            if content == nil && context == nil {
                finish(id: id, code: nil)
            } else {
                receiveNext(connection: connection, id: id)
            }
        }
    }

    /// Removes a connection that ended by itself, cancels it, and reports it. A failure after the WebSocket opened reads as
    /// `closed`, because the server stopped answering, not because the connection was refused. Runs on `queue`.
    private func finish(id: UInt64, code: String?) {
        let wasOpen = openIDs.remove(id) != nil
        guard let nwConnection = connections.removeValue(forKey: id) else { return }
        nwConnection.stateUpdateHandler = nil
        nwConnection.cancel()
        let reported: String? = (wasOpen && code == "unreachable") ? "closed" : code
        onClosed?(id, reported)
    }

    /// Maps a failure to the transport code of contracts.md, reading the local network denial from the path.
    static func failureCode(_ error: NWError, path: NWPath?) -> String {
        failureCode(error, localNetworkDenied: isLocalNetworkDenied(path))
    }

    /// The mapping itself, with the one path fact it reads. A denied local network is `local_network_denied` whatever the
    /// error says. Name resolution is `host_not_found`, TLS failures go to `tlsCode`, and everything else (refused, no
    /// route, timeout) is `unreachable`. A test passes the flag, because it cannot build an NWPath.
    static func failureCode(_ error: NWError, localNetworkDenied: Bool) -> String {
        if localNetworkDenied {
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
