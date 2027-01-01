#pragma once
// Socket seam for the Home Assistant driver (architecture Decision 2). An adapter opens one WebSocket per connection
// id, sends text messages on it and reports its events through the sink. The core chooses the connection ids.
// No windows.h here.
#include <cstdint>
#include <optional>
#include <string>

namespace telaviva {

// Receives transport events on transport threads. The Home Assistant driver only posts them to its executor.
struct IHaTransportSink {
    virtual ~IHaTransportSink() = default;
    virtual void onOpened(uint64_t connection) = 0;
    // One complete WebSocket text message, as UTF-8.
    virtual void onReceived(uint64_t connection, std::string text) = 0;
    // The error is a transport code from the connection errors table (unreachable, host_not_found,
    // local_network_denied, tls_untrusted, tls_failed, closed), or nullopt when the connection ended cleanly.
    virtual void onClosed(uint64_t connection, std::optional<std::string> error) = 0;
};

struct IHaTransport {
    virtual ~IHaTransport() = default;
    // Installs the sink, or removes it with nullptr. Events are not delivered without one.
    virtual void setSink(IHaTransportSink* sink) = 0;
    // Starts a connection to a ws:// or wss:// address. TLS uses the operating system's certificate checks, with nothing ignored.
    virtual void open(uint64_t connection, const std::string& url) = 0;
    // Queues one text message on a connection, in order. Ignored for an unknown connection.
    virtual void send(uint64_t connection, const std::string& text) = 0;
    // Cancels a pending connect or closes the socket. No event for this connection is delivered after it returns.
    virtual void close(uint64_t connection) = 0;
};

}  // namespace telaviva
