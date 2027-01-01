#include "WebSocketTransport.h"

#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Networking.Sockets.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Web.h>

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using winrt::Windows::Foundation::Uri;
using winrt::Windows::Networking::Sockets::MessageWebSocket;
using winrt::Windows::Networking::Sockets::MessageWebSocketControl;
using winrt::Windows::Networking::Sockets::MessageWebSocketMessageReceivedEventArgs;
using winrt::Windows::Networking::Sockets::MessageWebSocketReceiveMode;
using winrt::Windows::Networking::Sockets::SocketMessageType;
using winrt::Windows::Networking::Sockets::WebSocketClosedEventArgs;
using winrt::Windows::Networking::Sockets::WebSocketError;
using winrt::Windows::Foundation::IAsyncAction;
using winrt::Windows::Storage::Streams::DataReader;
using winrt::Windows::Storage::Streams::DataWriter;
using winrt::Windows::Storage::Streams::UnicodeEncoding;
using winrt::Windows::Web::WebErrorStatus;

namespace telaviva {

namespace {

// The largest message in either direction: the core's own limit for one WebSocket text message.
constexpr uint32_t kMaxMessageBytes = 16u * 1024u * 1024u;
// The WinHTTP error codes start at 12000, and each one is HRESULT_FROM_WIN32 of its code.
constexpr uint32_t kWinHttpErrorBase = 12000u;

// HRESULT_FROM_WIN32 of a WinHTTP error, given its offset from the base (winhttp.h names them ERROR_WINHTTP_*).
constexpr int32_t winHttpError(uint32_t offset)
{
    return static_cast<int32_t>(0x80070000u | (kWinHttpErrorBase + offset));
}

// One connection. Its fields after the socket are guarded by the state's lock.
struct WebSocketConnection {
    uint64_t id = 0;
    MessageWebSocket socket{nullptr};
    IAsyncAction connect{nullptr};
    // True once the socket is open and the sink has been told.
    bool opened = false;
    bool closed = false;
    bool writing = false;
    std::deque<std::string> pending;
};

}  // namespace

struct WebSocketState {
    std::recursive_mutex mutex;
    IHaTransportSink* sink = nullptr;
    std::map<uint64_t, std::shared_ptr<WebSocketConnection>> connections;
};

// Maps a failed WebSocket operation to a transport code. Certificate statuses are tls_untrusted, name resolution
// is host_not_found, and the other TLS failures are tls_failed. Anything else is unreachable before the socket
// opened and closed after it.
std::string webSocketFailureCode(std::optional<int32_t> hresult, bool opened)
{
    if (hresult) {
        switch (WebSocketError::GetStatus(*hresult)) {
        case WebErrorStatus::CertificateCommonNameIsIncorrect:
        case WebErrorStatus::CertificateExpired:
        case WebErrorStatus::CertificateContainsErrors:
        case WebErrorStatus::CertificateRevoked:
        case WebErrorStatus::CertificateIsInvalid:
            return "tls_untrusted";
        case WebErrorStatus::HostNameNotResolved:
            return "host_not_found";
        default:
            break;
        }
        // The WinHTTP codes behind the same failures, which the status mapping above does not always name.
        if (*hresult == winHttpError(37) || *hresult == winHttpError(38) || *hresult == winHttpError(45) ||
            *hresult == winHttpError(57) || *hresult == winHttpError(169) || *hresult == winHttpError(170) ||
            *hresult == winHttpError(179)) {
            return "tls_untrusted";
        }
        if (*hresult == winHttpError(157) || *hresult == winHttpError(175)) {
            return "tls_failed";
        }
    }
    return opened ? "closed" : "unreachable";
}

namespace {

// Cancels a pending connect and closes the socket, which ends the connection. Caller holds the lock.
void shutDownLocked(WebSocketConnection& conn)
{
    conn.closed = true;
    conn.pending.clear();
    try {
        if (conn.connect) {
            conn.connect.Cancel();
        }
    } catch (...) {
        // Cancelling a finished operation may fail; the close below still ends the connection.
    }
    try {
        conn.socket.Close(1000, winrt::hstring{});
    } catch (...) {
        // Not connected, or already closed.
    }
}

// Ends a connection once, forgets it and reports why. Caller holds the lock.
void finishLocked(WebSocketState& state, const std::shared_ptr<WebSocketConnection>& conn,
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

winrt::fire_and_forget writeLoop(std::shared_ptr<WebSocketState> state, std::shared_ptr<WebSocketConnection> conn);

// Reports the open once, and starts the writes queued before it. Caller holds the lock.
void markOpenedLocked(const std::shared_ptr<WebSocketState>& state, const std::shared_ptr<WebSocketConnection>& conn)
{
    if (conn->opened) {
        return;
    }
    conn->opened = true;
    if (state->sink != nullptr) {
        state->sink->onOpened(conn->id);
    }
    if (!conn->pending.empty() && !conn->writing) {
        conn->writing = true;
        writeLoop(state, conn);
    }
}

// Waits for the connect, then reports the open or the failure. A connection closed meanwhile reports nothing.
winrt::fire_and_forget connectAndReport(std::shared_ptr<WebSocketState> state, std::shared_ptr<WebSocketConnection> conn)
{
    IAsyncAction connect = conn->connect;
    std::optional<int32_t> hresult;
    bool failed = false;
    try {
        co_await connect;
    } catch (const winrt::hresult_error& error) {
        failed = true;
        hresult = error.code();
    } catch (...) {
        failed = true;
    }

    std::lock_guard<std::recursive_mutex> lock(state->mutex);
    if (conn->closed) {
        co_return;
    }
    if (failed) {
        finishLocked(*state, conn, webSocketFailureCode(hresult, false));
        co_return;
    }
    markOpenedLocked(state, conn);
}

// Sends queued messages one at a time, so StoreAsync calls never overlap.
winrt::fire_and_forget writeLoop(std::shared_ptr<WebSocketState> state, std::shared_ptr<WebSocketConnection> conn)
{
    for (;;) {
        std::string text;
        {
            std::lock_guard<std::recursive_mutex> lock(state->mutex);
            if (conn->closed || conn->pending.empty()) {
                conn->writing = false;
                co_return;
            }
            text = std::move(conn->pending.front());
            conn->pending.pop_front();
        }

        bool failed = false;
        try {
            const std::vector<uint8_t> bytes(text.begin(), text.end());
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

// A complete text message. Binary messages and messages over the limit end the connection: the core only reads text.
void onMessage(const std::weak_ptr<WebSocketState>& weakState, const std::weak_ptr<WebSocketConnection>& weakConn,
               const MessageWebSocketMessageReceivedEventArgs& args)
{
    const std::shared_ptr<WebSocketState> state = weakState.lock();
    const std::shared_ptr<WebSocketConnection> conn = weakConn.lock();
    if (!state || !conn) {
        return;
    }
    try {
        std::lock_guard<std::recursive_mutex> lock(state->mutex);
        if (conn->closed) {
            return;
        }
        if (args.MessageType() != SocketMessageType::Utf8) {
            finishLocked(*state, conn, std::string("closed"));
            return;
        }
        markOpenedLocked(state, conn);
        DataReader reader = args.GetDataReader();
        reader.UnicodeEncoding(UnicodeEncoding::Utf8);
        const uint32_t size = reader.UnconsumedBufferLength();
        if (size > kMaxMessageBytes) {
            finishLocked(*state, conn, std::string("closed"));
            return;
        }
        std::vector<uint8_t> bytes(size);
        if (size > 0) {
            reader.ReadBytes(bytes);
        }
        if (state->sink != nullptr) {
            state->sink->onReceived(conn->id, std::string(bytes.begin(), bytes.end()));
        }
    } catch (...) {
        // An event handler must not throw into the thread pool. The connection is then reported by its close.
    }
}

// The remote side closed the socket. Before it opened, the connect reports the failure instead.
void onClosedByPeer(const std::weak_ptr<WebSocketState>& weakState, const std::weak_ptr<WebSocketConnection>& weakConn)
{
    const std::shared_ptr<WebSocketState> state = weakState.lock();
    const std::shared_ptr<WebSocketConnection> conn = weakConn.lock();
    if (!state || !conn) {
        return;
    }
    try {
        std::lock_guard<std::recursive_mutex> lock(state->mutex);
        if (!conn->opened) {
            return;
        }
        finishLocked(*state, conn, std::nullopt);
    } catch (...) {
        // See onMessage.
    }
}

}  // namespace

WebSocketTransport::WebSocketTransport() : state_(std::make_shared<WebSocketState>()) {}

WebSocketTransport::~WebSocketTransport()
{
    std::map<uint64_t, std::shared_ptr<WebSocketConnection>> open;
    {
        std::lock_guard<std::recursive_mutex> lock(state_->mutex);
        open.swap(state_->connections);
        for (const auto& entry : open) {
            shutDownLocked(*entry.second);
        }
        state_->sink = nullptr;
    }
}

void WebSocketTransport::setSink(IHaTransportSink* sink)
{
    std::lock_guard<std::recursive_mutex> lock(state_->mutex);
    state_->sink = sink;
}

void WebSocketTransport::open(uint64_t connection, const std::string& url)
{
    std::lock_guard<std::recursive_mutex> lock(state_->mutex);
    const auto previous = state_->connections.find(connection);
    if (previous != state_->connections.end()) {
        shutDownLocked(*previous->second);
        state_->connections.erase(previous);
    }

    auto conn = std::make_shared<WebSocketConnection>();
    conn->id = connection;
    try {
        conn->socket = MessageWebSocket{};
        MessageWebSocketControl control = conn->socket.Control();
        // Text messages only, and whole messages only: the core needs no partial delivery.
        control.MessageType(SocketMessageType::Utf8);
        control.MaxMessageSize(kMaxMessageBytes);
        control.ReceiveMode(MessageWebSocketReceiveMode::FullMessage);
        // No certificate error is ignored: IgnorableServerCertificateErrors stays empty.
        conn->socket.MessageReceived([weakState = std::weak_ptr<WebSocketState>(state_),
                                      weakConn = std::weak_ptr<WebSocketConnection>(conn)](
                                         const MessageWebSocket&, const MessageWebSocketMessageReceivedEventArgs& args) {
            onMessage(weakState, weakConn, args);
        });
        conn->socket.Closed([weakState = std::weak_ptr<WebSocketState>(state_),
                             weakConn = std::weak_ptr<WebSocketConnection>(conn)](
                                const auto&, const WebSocketClosedEventArgs&) { onClosedByPeer(weakState, weakConn); });
        conn->connect = conn->socket.ConnectAsync(Uri{winrt::to_hstring(url)});
    } catch (...) {
        // An address the system refuses never starts. It is reported like an unreachable server.
        if (state_->sink != nullptr) {
            state_->sink->onClosed(connection, std::string("unreachable"));
        }
        return;
    }

    state_->connections[connection] = conn;
    connectAndReport(state_, conn);
}

void WebSocketTransport::send(uint64_t connection, const std::string& text)
{
    std::lock_guard<std::recursive_mutex> lock(state_->mutex);
    const auto found = state_->connections.find(connection);
    if (found == state_->connections.end() || found->second->closed || text.empty()) {
        return;
    }
    const std::shared_ptr<WebSocketConnection> conn = found->second;
    conn->pending.push_back(text);
    // Messages queued before the connect completes are started when it does.
    if (conn->opened && !conn->writing) {
        conn->writing = true;
        writeLoop(state_, conn);
    }
}

void WebSocketTransport::close(uint64_t connection)
{
    std::lock_guard<std::recursive_mutex> lock(state_->mutex);
    const auto found = state_->connections.find(connection);
    if (found == state_->connections.end()) {
        return;
    }
    const std::shared_ptr<WebSocketConnection> conn = found->second;
    state_->connections.erase(found);
    // No sink call here: after close() returns, no event for this connection is delivered.
    shutDownLocked(*conn);
}

}  // namespace telaviva
