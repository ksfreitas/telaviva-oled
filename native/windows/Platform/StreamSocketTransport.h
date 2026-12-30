#pragma once
// Socket adapter over Windows.Networking.Sockets.StreamSocket (architecture Decision 1). TLS uses
// the operating system's certificate checks, with nothing ignored. Connects and reads run as
// C++/WinRT coroutines on thread-pool threads. The sink is called with the adapter's lock held, so
// it must only post work, as MqttDriver does. No windows.h here.
#include "IMqttTransport.h"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace telaviva {

// Lock, sink and connections, shared with the coroutines so they outlive the adapter safely.
// Defined in StreamSocketTransport.cpp.
struct StreamSocketState;

class StreamSocketTransport final : public IMqttTransport {
public:
    StreamSocketTransport();
    // Closes every connection. No event is delivered after this returns.
    ~StreamSocketTransport() override;

    StreamSocketTransport(const StreamSocketTransport&) = delete;
    StreamSocketTransport& operator=(const StreamSocketTransport&) = delete;

    void setSink(IMqttTransportSink* sink) override;
    void open(uint64_t connection, const std::string& host, uint16_t port, bool tls) override;
    void send(uint64_t connection, const std::vector<uint8_t>& bytes) override;
    void close(uint64_t connection) override;

private:
    std::shared_ptr<StreamSocketState> state_;
};

}  // namespace telaviva
