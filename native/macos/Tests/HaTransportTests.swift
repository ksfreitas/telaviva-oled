import Foundation
import Network
import Security

// The mapping of a connection failure to the transport code of the core (contracts.md). The mapping takes a constructed
// error and no path, so the local-network check is not reached. Nothing here opens a socket.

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
}
