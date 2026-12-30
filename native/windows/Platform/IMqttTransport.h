#pragma once
// Socket seam for the MQTT driver (architecture Decision 1). An adapter opens one TCP or TLS
// connection per connection id, queues bytes on it and reports its events through the sink.
// The core chooses the connection ids. No windows.h here.
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace telaviva {

// Receives transport events on transport threads. The MQTT driver only posts them to its executor.
struct IMqttTransportSink {
    virtual ~IMqttTransportSink() = default;
    virtual void onOpened(uint64_t connection) = 0;
    virtual void onReceived(uint64_t connection, std::vector<uint8_t> bytes) = 0;
    // The error is a transport code from the connection errors table (unreachable, host_not_found,
    // tls_untrusted, tls_failed), or nullopt when the connection ended cleanly or failed after it opened.
    virtual void onClosed(uint64_t connection, std::optional<std::string> error) = 0;
};

struct IMqttTransport {
    virtual ~IMqttTransport() = default;
    // Installs the sink, or removes it with nullptr. Events are not delivered without one.
    virtual void setSink(IMqttTransportSink* sink) = 0;
    // Starts a connection. TLS uses the operating system's certificate checks, with nothing ignored.
    virtual void open(uint64_t connection, const std::string& host, uint16_t port, bool tls) = 0;
    // Queues bytes on a connection, in order. Ignored for an unknown connection.
    virtual void send(uint64_t connection, const std::vector<uint8_t>& bytes) = 0;
    // Cancels a pending connect or closes the socket. No event for this connection is delivered after it returns.
    virtual void close(uint64_t connection) = 0;
};

}  // namespace telaviva
