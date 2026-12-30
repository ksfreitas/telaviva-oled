#include "StreamSocketTransport.h"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Networking.h>
#include <winrt/Windows.Networking.Sockets.h>
#include <winrt/Windows.Storage.Streams.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using winrt::Windows::Foundation::IAsyncAction;
using winrt::Windows::Networking::HostName;
using winrt::Windows::Networking::Sockets::SocketError;
using winrt::Windows::Networking::Sockets::SocketErrorStatus;
using winrt::Windows::Networking::Sockets::SocketProtectionLevel;
using winrt::Windows::Networking::Sockets::SocketSslErrorSeverity;
using winrt::Windows::Networking::Sockets::StreamSocket;
using winrt::Windows::Storage::Streams::DataReader;
using winrt::Windows::Storage::Streams::DataWriter;
using winrt::Windows::Storage::Streams::InputStreamOptions;

namespace telaviva {

namespace {

constexpr uint32_t kReadChunkBytes = 16384;

}  // namespace

// One connection. Its fields after the socket are guarded by the state's lock.
struct StreamConnection {
    uint64_t id = 0;
    StreamSocket socket{nullptr};
    IAsyncAction connect{nullptr};
    bool connected = false;
    bool closed = false;
    bool writing = false;
    std::deque<std::vector<uint8_t>> pending;
};

struct StreamSocketState {
    std::recursive_mutex mutex;
    IMqttTransportSink* sink = nullptr;
    std::map<uint64_t, std::shared_ptr<StreamConnection>> connections;
};

namespace {

// True when Windows rejected the server certificate with a severity other than none.
bool severeCertificate(const StreamSocket& socket)
{
    try {
        return socket.Information().ServerCertificateErrorSeverity() != SocketSslErrorSeverity::None;
    } catch (...) {
        return false;
    }
}

// Maps a failed connect to a transport code from the connection errors table. The hresult is absent
// for an exception that is not a WinRT error.
std::string connectErrorCode(const StreamSocket& socket, bool tls, std::optional<int32_t> hresult)
{
    if (tls && severeCertificate(socket)) {
        return "tls_untrusted";
    }
    if (hresult) {
        switch (SocketError::GetStatus(*hresult)) {
        case SocketErrorStatus::CertificateExpired:
        case SocketErrorStatus::CertificateUntrustedRoot:
        case SocketErrorStatus::CertificateCommonNameIsIncorrect:
        case SocketErrorStatus::CertificateWrongUsage:
        case SocketErrorStatus::CertificateRevoked:
        case SocketErrorStatus::CertificateNoRevocationCheck:
        case SocketErrorStatus::CertificateRevocationServerOffline:
        case SocketErrorStatus::CertificateIsInvalid:
            return "tls_untrusted";
        case SocketErrorStatus::HostNotFound:
        case SocketErrorStatus::NonAuthoritativeHostNotFound:
        case SocketErrorStatus::NoAddressesFound:
            return "host_not_found";
        case SocketErrorStatus::ConnectionRefused:
        case SocketErrorStatus::ConnectionTimedOut:
        case SocketErrorStatus::NetworkIsUnreachable:
        case SocketErrorStatus::UnreachableHost:
        case SocketErrorStatus::NetworkIsDown:
        case SocketErrorStatus::HostIsDown:
            return "unreachable";
        default:
            break;
        }
    }
    // Any other failure of a TLS connect is a handshake failure; a plain connect failure is unreachable.
    return tls ? "tls_failed" : "unreachable";
}

// Cancels a pending connect and closes the socket, which ends a pending read or write. Caller holds the lock.
void shutDownLocked(StreamConnection& conn)
{
    conn.closed = true;
    conn.pending.clear();
    try {
        if (conn.connect) {
            conn.connect.Cancel();
        }
    } catch (...) {
        // Cancelling a finished operation may fail; the socket close below still ends the connection.
    }
    try {
        conn.socket.Close();
    } catch (...) {
        // Already closed.
    }
}

// Ends a connection once, forgets it and reports why. Caller holds the lock.
void finishLocked(StreamSocketState& state, const std::shared_ptr<StreamConnection>& conn,
                  std::optional<std::string> error)
{
    if (conn->closed) {
        return;
    }
    shutDownLocked(*conn);
    const auto found = state.connections.find(conn->id);
    if (found != state.connections.end() && found->second == conn) {
        state.connections.erase(found);
    }
    if (state.sink != nullptr) {
        state.sink->onClosed(conn->id, std::move(error));
    }
}

winrt::fire_and_forget writeLoop(std::shared_ptr<StreamSocketState> state, std::shared_ptr<StreamConnection> conn);

// Connects, reports the result, then reads until the stream ends. Only one read is ever pending.
winrt::fire_and_forget connectAndRead(std::shared_ptr<StreamSocketState> state,
                                      std::shared_ptr<StreamConnection> conn, bool tls)
{
    IAsyncAction connect = conn->connect;
    std::optional<std::string> failure;
    try {
        co_await connect;
    } catch (const winrt::hresult_error& error) {
        failure = connectErrorCode(conn->socket, tls, error.code());
    } catch (...) {
        failure = connectErrorCode(conn->socket, tls, std::nullopt);
    }

    // The reader is made under the lock: close() holds the same lock, so the socket cannot be closed in between.
    DataReader reader{nullptr};
    {
        std::lock_guard<std::recursive_mutex> lock(state->mutex);
        if (conn->closed) {
            co_return;
        }
        if (failure) {
            finishLocked(*state, conn, std::move(failure));
            co_return;
        }
        try {
            reader = DataReader{conn->socket.InputStream()};
            reader.InputStreamOptions(InputStreamOptions::Partial);
        } catch (...) {
            finishLocked(*state, conn, std::nullopt);
            co_return;
        }
        conn->connected = true;
        if (state->sink != nullptr) {
            state->sink->onOpened(conn->id);
        }
        if (!conn->pending.empty() && !conn->writing) {
            conn->writing = true;
            writeLoop(state, conn);
        }
    }

    // An exception must not leave a coroutine: every WinRT call here is inside a try.
    for (;;) {
        uint32_t count = 0;
        try {
            count = co_await reader.LoadAsync(kReadChunkBytes);
        } catch (...) {
            // Aborted by close(), or a failure after the connection opened: both end the stream.
            count = 0;
        }

        std::lock_guard<std::recursive_mutex> lock(state->mutex);
        if (conn->closed) {
            co_return;
        }
        if (count == 0) {
            finishLocked(*state, conn, std::nullopt);
            co_return;
        }
        std::vector<uint8_t> bytes(count);
        try {
            reader.ReadBytes(bytes);
        } catch (...) {
            finishLocked(*state, conn, std::nullopt);
            co_return;
        }
        if (state->sink != nullptr) {
            state->sink->onReceived(conn->id, std::move(bytes));
        }
    }
}

// Sends queued writes one at a time, so StoreAsync calls never overlap.
winrt::fire_and_forget writeLoop(std::shared_ptr<StreamSocketState> state, std::shared_ptr<StreamConnection> conn)
{
    for (;;) {
        std::vector<uint8_t> bytes;
        {
            std::lock_guard<std::recursive_mutex> lock(state->mutex);
            if (conn->closed || conn->pending.empty()) {
                conn->writing = false;
                co_return;
            }
            bytes = std::move(conn->pending.front());
            conn->pending.pop_front();
        }

        bool failed = false;
        try {
            DataWriter writer{conn->socket.OutputStream()};
            writer.WriteBytes(bytes);
            co_await writer.StoreAsync();
            // Detached so that the writer does not close the socket's output stream.
            writer.DetachStream();
        } catch (...) {
            failed = true;
        }
        if (failed) {
            std::lock_guard<std::recursive_mutex> lock(state->mutex);
            conn->writing = false;
            finishLocked(*state, conn, std::nullopt);
            co_return;
        }
    }
}

}  // namespace

StreamSocketTransport::StreamSocketTransport() : state_(std::make_shared<StreamSocketState>()) {}

StreamSocketTransport::~StreamSocketTransport()
{
    std::map<uint64_t, std::shared_ptr<StreamConnection>> open;
    {
        std::lock_guard<std::recursive_mutex> lock(state_->mutex);
        open.swap(state_->connections);
        for (const auto& entry : open) {
            shutDownLocked(*entry.second);
        }
        state_->sink = nullptr;
    }
}

void StreamSocketTransport::setSink(IMqttTransportSink* sink)
{
    std::lock_guard<std::recursive_mutex> lock(state_->mutex);
    state_->sink = sink;
}

void StreamSocketTransport::open(uint64_t connection, const std::string& host, uint16_t port, bool tls)
{
    std::lock_guard<std::recursive_mutex> lock(state_->mutex);
    const auto previous = state_->connections.find(connection);
    if (previous != state_->connections.end()) {
        shutDownLocked(*previous->second);
        state_->connections.erase(previous);
    }

    auto conn = std::make_shared<StreamConnection>();
    conn->id = connection;
    try {
        conn->socket = StreamSocket{};
        const HostName name{winrt::to_hstring(host)};
        const winrt::hstring service = winrt::to_hstring(static_cast<uint32_t>(port));
        if (tls) {
            conn->connect = conn->socket.ConnectAsync(name, service, SocketProtectionLevel::Tls12);
        } else {
            conn->connect = conn->socket.ConnectAsync(name, service);
        }
    } catch (...) {
        // An invalid host name throws from HostName. The connection never starts.
        if (state_->sink != nullptr) {
            state_->sink->onClosed(connection, std::string("unreachable"));
        }
        return;
    }

    state_->connections[connection] = conn;
    connectAndRead(state_, conn, tls);
}

void StreamSocketTransport::send(uint64_t connection, const std::vector<uint8_t>& bytes)
{
    std::lock_guard<std::recursive_mutex> lock(state_->mutex);
    const auto found = state_->connections.find(connection);
    if (found == state_->connections.end() || found->second->closed || bytes.empty()) {
        return;
    }
    const std::shared_ptr<StreamConnection> conn = found->second;
    conn->pending.push_back(bytes);
    // Writes queued before the connect completes are started when it does.
    if (conn->connected && !conn->writing) {
        conn->writing = true;
        writeLoop(state_, conn);
    }
}

void StreamSocketTransport::close(uint64_t connection)
{
    std::lock_guard<std::recursive_mutex> lock(state_->mutex);
    const auto found = state_->connections.find(connection);
    if (found == state_->connections.end()) {
        return;
    }
    const std::shared_ptr<StreamConnection> conn = found->second;
    state_->connections.erase(found);
    // No sink call here: after close() returns, no event for this connection is delivered.
    shutDownLocked(*conn);
}

}  // namespace telaviva
