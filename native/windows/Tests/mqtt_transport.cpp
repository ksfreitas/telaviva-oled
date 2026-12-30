#include "TestHarness.h"

#include "Platform/IMqttTransport.h"
#include "Platform/StreamSocketTransport.h"

#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <iterator>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#pragma comment(lib, "ole32.lib")

using telaviva::IMqttTransportSink;
using telaviva::StreamSocketTransport;

namespace {

using namespace std::chrono_literals;

// Makes this thread a multithreaded apartment, which StreamSocket needs. Plain COM is used rather
// than C++/WinRT, because the Tests project has no C++/WinRT package of its own.
void initApartment()
{
    // S_FALSE means the thread already had the apartment; a different mode is reported by the checks that follow.
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
}

// One transport event, as the sink received it.
struct TransportEvent {
    enum class Kind { Opened, Received, Closed };
    Kind kind = Kind::Opened;
    uint64_t connection = 0;
    std::vector<uint8_t> bytes;
    std::optional<std::string> error;
};

// Records the sink's events. Safe to read while transport threads write.
class EventLog final : public IMqttTransportSink {
public:
    void onOpened(uint64_t connection) override
    {
        add(TransportEvent{TransportEvent::Kind::Opened, connection, {}, std::nullopt});
    }

    void onReceived(uint64_t connection, std::vector<uint8_t> bytes) override
    {
        add(TransportEvent{TransportEvent::Kind::Received, connection, std::move(bytes), std::nullopt});
    }

    void onClosed(uint64_t connection, std::optional<std::string> error) override
    {
        add(TransportEvent{TransportEvent::Kind::Closed, connection, {}, std::move(error)});
    }

    // From this call on, any event is counted as late. Used to check that close() silences a connection.
    void markCloseCalled()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        afterClose_ = true;
    }

    int lateEvents() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return late_;
    }

    std::vector<TransportEvent> snapshot() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return events_;
    }

    // Waits until the predicate holds for the events so far, or the timeout passes.
    bool waitUntil(const std::function<bool(const std::vector<TransportEvent>&)>& predicate,
                   std::chrono::milliseconds timeout) const
    {
        std::unique_lock<std::mutex> lock(mutex_);
        return changed_.wait_for(lock, timeout, [&] { return predicate(events_); });
    }

private:
    void add(TransportEvent event)
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (afterClose_) {
                ++late_;
            }
            events_.push_back(std::move(event));
        }
        changed_.notify_all();
    }

    mutable std::mutex mutex_;
    mutable std::condition_variable changed_;
    std::vector<TransportEvent> events_;
    bool afterClose_ = false;
    int late_ = 0;
};

bool hasOpened(const std::vector<TransportEvent>& events, uint64_t connection)
{
    return std::any_of(events.begin(), events.end(), [connection](const TransportEvent& event) {
        return event.kind == TransportEvent::Kind::Opened && event.connection == connection;
    });
}

bool hasClosed(const std::vector<TransportEvent>& events, uint64_t connection)
{
    return std::any_of(events.begin(), events.end(), [connection](const TransportEvent& event) {
        return event.kind == TransportEvent::Kind::Closed && event.connection == connection;
    });
}

// The error of the first closed event for a connection.
std::optional<std::string> closedError(const std::vector<TransportEvent>& events, uint64_t connection)
{
    for (const TransportEvent& event : events) {
        if (event.kind == TransportEvent::Kind::Closed && event.connection == connection) {
            return event.error;
        }
    }
    return std::nullopt;
}

// Every byte received on one connection, in order.
std::vector<uint8_t> receivedOn(const std::vector<TransportEvent>& events, uint64_t connection)
{
    std::vector<uint8_t> all;
    for (const TransportEvent& event : events) {
        if (event.kind == TransportEvent::Kind::Received && event.connection == connection) {
            all.insert(all.end(), event.bytes.begin(), event.bytes.end());
        }
    }
    return all;
}

bool containsBytes(const std::vector<uint8_t>& haystack, const std::vector<uint8_t>& needle)
{
    return std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end()) != haystack.end();
}

// MQTT 3.1.1 CONNECT with clean session and a 60 s keep-alive. Bodies here stay under 128 bytes.
std::vector<uint8_t> connectPacket(const std::string& clientId)
{
    std::vector<uint8_t> body{0x00, 0x04, 'M', 'Q', 'T', 'T', 0x04, 0x02, 0x00, 0x3C};
    body.push_back(static_cast<uint8_t>(clientId.size() >> 8));
    body.push_back(static_cast<uint8_t>(clientId.size() & 0xFF));
    body.insert(body.end(), clientId.begin(), clientId.end());
    std::vector<uint8_t> packet{0x10, static_cast<uint8_t>(body.size())};
    packet.insert(packet.end(), body.begin(), body.end());
    return packet;
}

// SUBSCRIBE with one filter at QoS 0.
std::vector<uint8_t> subscribePacket(uint16_t packetId, const std::string& filter)
{
    std::vector<uint8_t> body{static_cast<uint8_t>(packetId >> 8), static_cast<uint8_t>(packetId & 0xFF)};
    body.push_back(static_cast<uint8_t>(filter.size() >> 8));
    body.push_back(static_cast<uint8_t>(filter.size() & 0xFF));
    body.insert(body.end(), filter.begin(), filter.end());
    body.push_back(0x00);
    std::vector<uint8_t> packet{0x82, static_cast<uint8_t>(body.size())};
    packet.insert(packet.end(), body.begin(), body.end());
    return packet;
}

// Finds the test server script: the repository's tools/tests folder, searched upward from the test executable.
std::filesystem::path findServerScript()
{
    wchar_t module[MAX_PATH * 4] = {};
    const DWORD length = GetModuleFileNameW(nullptr, module, static_cast<DWORD>(std::size(module)));
    if (length == 0 || length >= std::size(module)) {
        return {};
    }
    std::filesystem::path dir = std::filesystem::path(std::wstring(module, length)).parent_path();
    for (int depth = 0; depth < 8 && !dir.empty(); ++depth, dir = dir.parent_path()) {
        const std::filesystem::path candidate = dir / L"tools" / L"tests" / L"mqtt-test-server.mjs";
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec)) {
            return candidate;
        }
    }
    return {};
}

// The Node test server on loopback, run as a hidden child process. Its stdin and stdout are pipes.
class NodeMqttServer {
public:
    enum class Start { Started, NotInstalled, Failed };

    NodeMqttServer() = default;
    ~NodeMqttServer() { stop(); }

    NodeMqttServer(const NodeMqttServer&) = delete;
    NodeMqttServer& operator=(const NodeMqttServer&) = delete;

    Start start(const std::filesystem::path& script)
    {
        SECURITY_ATTRIBUTES inheritable{};
        inheritable.nLength = sizeof(inheritable);
        inheritable.bInheritHandle = TRUE;

        HANDLE stdinRead = nullptr;
        HANDLE stdoutWrite = nullptr;
        if (!CreatePipe(&stdinRead, &stdinWrite_, &inheritable, 0)) {
            return Start::Failed;
        }
        if (!CreatePipe(&stdoutRead_, &stdoutWrite, &inheritable, 0)) {
            CloseHandle(stdinRead);
            closeHandles();
            return Start::Failed;
        }
        // The parent's ends must not be inherited, or the child would keep them open.
        SetHandleInformation(stdinWrite_, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(stdoutRead_, HANDLE_FLAG_INHERIT, 0);
        HANDLE nul = CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable,
                                 OPEN_EXISTING, 0, nullptr);

        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = stdinRead;
        startup.hStdOutput = stdoutWrite;
        startup.hStdError = nul != INVALID_HANDLE_VALUE ? nul : stdoutWrite;

        std::wstring commandLine = L"node.exe \"" + script.wstring() + L"\" --host 127.0.0.1 --port 0";
        PROCESS_INFORMATION info{};
        const BOOL created = CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                            nullptr, nullptr, &startup, &info);
        const DWORD error = created ? 0 : GetLastError();
        CloseHandle(stdinRead);
        CloseHandle(stdoutWrite);
        if (nul != INVALID_HANDLE_VALUE) {
            CloseHandle(nul);
        }
        if (!created) {
            closeHandles();
            return error == ERROR_FILE_NOT_FOUND ? Start::NotInstalled : Start::Failed;
        }
        CloseHandle(info.hThread);
        process_ = info.hProcess;

        // The server prints "listening <port>" once it is accepting connections.
        std::string line;
        const ULONGLONG deadline = GetTickCount64() + 10000;
        while (GetTickCount64() < deadline) {
            DWORD available = 0;
            if (!PeekNamedPipe(stdoutRead_, nullptr, 0, nullptr, &available, nullptr)) {
                break;
            }
            if (available == 0) {
                if (WaitForSingleObject(process_, 0) == WAIT_OBJECT_0) {
                    break;
                }
                Sleep(10);
                continue;
            }
            char c = 0;
            DWORD read = 0;
            if (!ReadFile(stdoutRead_, &c, 1, &read, nullptr) || read == 0 || c == '\n') {
                break;
            }
            line.push_back(c);
        }
        const std::string prefix = "listening ";
        if (line.compare(0, prefix.size(), prefix) != 0) {
            stop();
            return Start::Failed;
        }
        const unsigned long port = std::strtoul(line.c_str() + prefix.size(), nullptr, 10);
        if (port == 0 || port > 65535) {
            stop();
            return Start::Failed;
        }
        port_ = static_cast<uint16_t>(port);
        return Start::Started;
    }

    uint16_t port() const { return port_; }

    // Writes one JSON command line to the server's standard input.
    bool sendLine(const std::string& line) const
    {
        const std::string text = line + "\n";
        DWORD written = 0;
        return stdinWrite_ != nullptr &&
               WriteFile(stdinWrite_, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) != FALSE &&
               written == static_cast<DWORD>(text.size());
    }

    void stop()
    {
        if (process_ != nullptr) {
            sendLine(R"({"cmd":"quit"})");
            if (WaitForSingleObject(process_, 3000) != WAIT_OBJECT_0) {
                TerminateProcess(process_, 1);
            }
        }
        closeHandles();
    }

private:
    void closeHandles()
    {
        for (HANDLE* handle : {&process_, &stdinWrite_, &stdoutRead_}) {
            if (*handle != nullptr) {
                CloseHandle(*handle);
                *handle = nullptr;
            }
        }
    }

    HANDLE process_ = nullptr;
    HANDLE stdinWrite_ = nullptr;
    HANDLE stdoutRead_ = nullptr;
    uint16_t port_ = 0;
};

}  // namespace

TEST(mqtt_transport_connects_exchanges_connack_and_receives_live_and_retained_messages)
{
    initApartment();
    const std::filesystem::path script = findServerScript();
    CHECK(!script.empty());
    if (script.empty()) {
        return;
    }
    NodeMqttServer node;
    const NodeMqttServer::Start started = node.start(script);
    if (started == NodeMqttServer::Start::NotInstalled) {
        std::printf("mqtt_transport: node is not on PATH, so the broker checks were skipped\n");
        return;
    }
    CHECK(started == NodeMqttServer::Start::Started);
    if (started != NodeMqttServer::Start::Started) {
        return;
    }

    EventLog log;
    StreamSocketTransport transport;
    transport.setSink(&log);
    const uint16_t port = node.port();

    // First client: CONNECT, then SUBSCRIBE; a publish reaches it live.
    transport.open(1, "127.0.0.1", port, false);
    CHECK(log.waitUntil([](const std::vector<TransportEvent>& e) { return hasOpened(e, 1); }, 10s));
    transport.send(1, connectPacket("telaviva-test-1"));
    const std::vector<uint8_t> connack{0x20, 0x02, 0x00, 0x00};
    CHECK(log.waitUntil([&connack](const std::vector<TransportEvent>& e) {
        return containsBytes(receivedOn(e, 1), connack);
    }, 10s));
    transport.send(1, subscribePacket(1, "a/b"));
    const std::vector<uint8_t> suback{0x90, 0x03, 0x00, 0x01, 0x00};
    CHECK(log.waitUntil([&suback](const std::vector<TransportEvent>& e) {
        return containsBytes(receivedOn(e, 1), suback);
    }, 10s));

    // The publish is stored as retained and delivered to the subscriber at QoS 0, without the retain flag.
    CHECK(node.sendLine(R"({"cmd":"publish","topic":"a/b","payload":"hello","retain":true})"));
    const std::vector<uint8_t> live{0x30, 0x0A, 0x00, 0x03, 'a', '/', 'b', 'h', 'e', 'l', 'l', 'o'};
    CHECK(log.waitUntil([&live](const std::vector<TransportEvent>& e) {
        return containsBytes(receivedOn(e, 1), live);
    }, 10s));

    // A second client that subscribes later receives the retained copy, with the retain flag set.
    transport.open(2, "127.0.0.1", port, false);
    CHECK(log.waitUntil([](const std::vector<TransportEvent>& e) { return hasOpened(e, 2); }, 10s));
    transport.send(2, connectPacket("telaviva-test-2"));
    CHECK(log.waitUntil([&connack](const std::vector<TransportEvent>& e) {
        return containsBytes(receivedOn(e, 2), connack);
    }, 10s));
    transport.send(2, subscribePacket(1, "a/b"));
    const std::vector<uint8_t> retained{0x31, 0x0A, 0x00, 0x03, 'a', '/', 'b', 'h', 'e', 'l', 'l', 'o'};
    CHECK(log.waitUntil([&retained](const std::vector<TransportEvent>& e) {
        return containsBytes(receivedOn(e, 2), retained);
    }, 10s));

    // After close(), nothing more is delivered for either connection.
    transport.close(1);
    transport.close(2);
    log.markCloseCalled();
    std::this_thread::sleep_for(200ms);
    CHECK_EQ(log.lateEvents(), 0);
    node.stop();
}

TEST(mqtt_transport_refused_port_reports_unreachable)
{
    initApartment();
    EventLog log;
    StreamSocketTransport transport;
    transport.setSink(&log);

    // Port 1 has no listener on loopback, so the connection is refused.
    transport.open(1, "127.0.0.1", 1, false);
    CHECK(log.waitUntil([](const std::vector<TransportEvent>& e) { return hasClosed(e, 1); }, 10s));
    CHECK(closedError(log.snapshot(), 1) == std::optional<std::string>("unreachable"));
    transport.close(1);
}

TEST(mqtt_transport_invalid_host_name_reports_unreachable_at_once)
{
    initApartment();
    EventLog log;
    StreamSocketTransport transport;
    transport.setSink(&log);

    // HostName rejects a name with spaces before any connect starts, so the report is immediate.
    transport.open(1, "bad host name", 1883, false);
    CHECK(closedError(log.snapshot(), 1) == std::optional<std::string>("unreachable"));
    transport.close(1);
}

TEST(mqtt_transport_close_cancels_a_pending_connect_and_delivers_nothing_after)
{
    initApartment();
    EventLog log;
    StreamSocketTransport transport;
    transport.setSink(&log);

    // A non-routable address: the connect would normally hang until its timeout.
    transport.open(1, "10.255.255.1", 1883, false);
    transport.close(1);
    log.markCloseCalled();
    std::this_thread::sleep_for(300ms);
    CHECK_EQ(log.lateEvents(), 0);
}

TEST(mqtt_transport_destruction_with_connections_pending_is_clean)
{
    initApartment();
    EventLog log;
    {
        StreamSocketTransport transport;
        transport.setSink(&log);
        transport.open(1, "10.255.255.1", 1883, false);
        transport.open(2, "127.0.0.1", 1, false);
        transport.send(1, connectPacket("telaviva-test-3"));
        // The transport is destroyed with one connect pending and one refused.
    }
    // Destruction closed everything, so no event can arrive after it returned.
    log.markCloseCalled();
    std::this_thread::sleep_for(300ms);
    CHECK_EQ(log.lateEvents(), 0);
}
