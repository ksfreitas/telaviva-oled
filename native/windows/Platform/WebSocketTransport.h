#pragma once
// WebSocket adapter over Windows.Networking.Sockets.MessageWebSocket (architecture Decision 2). It delivers whole
// text messages, so the core needs no framing code. TLS uses the operating system's certificate checks, with nothing
// ignored. The connect runs as a C++/WinRT coroutine; the socket events arrive on thread-pool threads. The sink is
// called with the adapter's lock held, so it must only post work, as HaDriver does. No windows.h here.
#include "IHaTransport.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

namespace telaviva {

// Lock, sink and connections, shared with the coroutines and event handlers so they outlive the adapter safely.
// Defined in WebSocketTransport.cpp.
struct WebSocketState;

class WebSocketTransport final : public IHaTransport {
public:
    WebSocketTransport();
    // Closes every connection. No event is delivered after this returns.
    ~WebSocketTransport() override;

    WebSocketTransport(const WebSocketTransport&) = delete;
    WebSocketTransport& operator=(const WebSocketTransport&) = delete;

    void setSink(IHaTransportSink* sink) override;
    void open(uint64_t connection, const std::string& url) override;
    void send(uint64_t connection, const std::string& text) override;
    void close(uint64_t connection) override;

private:
    std::shared_ptr<WebSocketState> state_;
};

// The transport code for a failed WebSocket operation (see WebSocketTransport.cpp): hresult is the error of the
// operation when the system reported one, and opened says whether the socket had opened. Exposed for the tests, which
// check it with constructed HRESULT values.
std::string webSocketFailureCode(std::optional<int32_t> hresult, bool opened);

}  // namespace telaviva
