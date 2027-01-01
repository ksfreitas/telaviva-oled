import Foundation
import Network
import Security

// The mapping of a connection failure to the transport code of the core (contracts.md). The mapping takes a constructed
// error and the local-network denial as a flag, since a test cannot build an NWPath. Nothing here opens a socket.

private func expect(_ condition: @autoclosure () -> Bool, _ message: String) {
    guard condition() else { fatalError("HaTransportTests: \(message)") }
}

@main
private struct HaTransportTests {
    static func main() {
        nameResolutionFailuresAreHostNotFound()
        certificateFailuresAreTlsUntrusted()
        otherTlsFailuresAreTlsFailed()
        connectionFailuresAreUnreachable()
        deniedLocalNetworkIsLocalNetworkDenied()
        otherPathsKeepTheErrorCode()
        print("Home Assistant transport tests passed")
    }

    private static func nameResolutionFailuresAreHostNotFound() {
        expect(NetworkHaTransport.failureCode(.dns(1), path: nil) == "host_not_found",
               "a name that does not resolve is host_not_found")
    }

    /// A certificate the system refuses, and a host name that does not match it, are tls_untrusted.
    private static func certificateFailuresAreTlsUntrusted() {
        let refused: [OSStatus] = [errSSLBadCert, errSSLUnknownRootCert, errSSLCertExpired, errSSLXCertChainInvalid, -9843]
        for status in refused {
            expect(NetworkHaTransport.failureCode(.tls(status), path: nil) == "tls_untrusted",
                   "a certificate the system refuses is tls_untrusted")
        }
    }

    private static func otherTlsFailuresAreTlsFailed() {
        expect(NetworkHaTransport.failureCode(.tls(errSSLProtocol), path: nil) == "tls_failed",
               "another TLS failure is tls_failed")
    }

    /// A refused connection or a timeout is unreachable, so the client retries it.
    private static func connectionFailuresAreUnreachable() {
        expect(NetworkHaTransport.failureCode(.posix(.ECONNREFUSED), path: nil) == "unreachable",
               "a refused connection is unreachable")
        expect(NetworkHaTransport.failureCode(.posix(.ETIMEDOUT), path: nil) == "unreachable",
               "a timeout is unreachable")
    }

    /// A path whose local network access is denied is local_network_denied whatever the error says.
    private static func deniedLocalNetworkIsLocalNetworkDenied() {
        expect(NetworkHaTransport.failureCode(.posix(.ECONNREFUSED), localNetworkDenied: true) == "local_network_denied",
               "a denied local network is local_network_denied, even for a refused connection")
        expect(NetworkHaTransport.failureCode(.dns(1), localNetworkDenied: true) == "local_network_denied",
               "a denied local network is local_network_denied, even for a name that does not resolve")
    }

    /// A path that is not denied for local network access leaves the code to the error, as before the check existed.
    private static func otherPathsKeepTheErrorCode() {
        expect(NetworkHaTransport.failureCode(.dns(1), localNetworkDenied: false) == "host_not_found",
               "a name that does not resolve is host_not_found when the local network is not denied")
        expect(NetworkHaTransport.failureCode(.posix(.ECONNREFUSED), localNetworkDenied: false) == "unreachable",
               "a refused connection is unreachable when the local network is not denied")
        expect(NetworkHaTransport.failureCode(.tls(errSSLBadCert), localNetworkDenied: false) == "tls_untrusted",
               "a refused certificate is tls_untrusted when the local network is not denied")
    }
}
