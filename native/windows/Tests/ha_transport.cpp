#include "TestHarness.h"

#include "Platform/IHaTransport.h"
#include "Platform/WebSocketTransport.h"

// winsock2.h must come before windows.h. The loopback listener of the close test needs it.
#include <winsock2.h>
#include <windows.h>
#include <objbase.h>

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
#pragma comment(lib, "ws2_32.lib")

using telaviva::IHaTransportSink;
using telaviva::WebSocketTransport;

namespace {

using namespace std::chrono_literals;

// Makes this thread a multithreaded apartment, which the WinRT socket needs. Plain COM is used rather than
// C++/WinRT, because the Tests project has no C++/WinRT package of its own.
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
    std::string text;
    std::optional<std::string> error;
};

// Records the sink's events. Safe to read while transport threads write.
class EventLog final : public IHaTransportSink {
public:
    void onOpened(uint64_t connection) override
    {
        add(TransportEvent{TransportEvent::Kind::Opened, connection, {}, std::nullopt});
    }

    void onReceived(uint64_t connection, std::string text) override
    {
        add(TransportEvent{TransportEvent::Kind::Received, connection, std::move(text), std::nullopt});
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
    for (const TransportEvent& event : events) {
        if (event.kind == TransportEvent::Kind::Opened && event.connection == connection) {
            return true;
        }
    }
    return false;
}

bool hasClosed(const std::vector<TransportEvent>& events, uint64_t connection)
{
    for (const TransportEvent& event : events) {
        if (event.kind == TransportEvent::Kind::Closed && event.connection == connection) {
            return true;
        }
    }
    return false;
}

// Whether a text message containing the fragment has arrived on the connection.
bool receivedContaining(const std::vector<TransportEvent>& events, uint64_t connection, const std::string& fragment)
{
    for (const TransportEvent& event : events) {
        if (event.kind == TransportEvent::Kind::Received && event.connection == connection &&
            event.text.find(fragment) != std::string::npos) {
            return true;
        }
    }
    return false;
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
        const std::filesystem::path candidate = dir / L"tools" / L"tests" / L"ha-test-server.mjs";
        std::error_code ec;
        if (std::filesystem::exists(candidate, ec)) {
            return candidate;
        }
    }
    return {};
}

// The Node test server on loopback, run as a hidden child process. Its standard input is a pipe the test writes
// commands to. Its standard output is drained by a thread, so waitForLine can find the lines it prints later.
class NodeHaServer {
public:
    enum class Start { Started, NotInstalled, Failed };

    NodeHaServer() = default;
    ~NodeHaServer() { stop(); }

    NodeHaServer(const NodeHaServer&) = delete;
    NodeHaServer& operator=(const NodeHaServer&) = delete;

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
        reader_ = std::thread([this] { drainStdout(); });

        // The server prints "listening <port>" once it is accepting connections.
        const std::optional<std::string> listening = waitForLine(
            [](const std::string& line) { return line.rfind("listening ", 0) == 0; }, 10s);
        if (!listening) {
            stop();
            return Start::Failed;
        }
        const unsigned long port = std::strtoul(listening->c_str() + std::string("listening ").size(), nullptr, 10);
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

    // Waits until a line printed by the server matches, and returns it. Lines printed before the call count too.
    std::optional<std::string> waitForLine(const std::function<bool(const std::string&)>& match,
                                           std::chrono::milliseconds timeout)
    {
        std::unique_lock<std::mutex> lock(mutex_);
        std::optional<std::string> found;
        changed_.wait_for(lock, timeout, [&] {
            for (const std::string& line : lines_) {
                if (match(line)) {
                    found = line;
                    return true;
                }
            }
            return ended_;
        });
        return found;
    }

    void stop()
    {
        if (process_ != nullptr) {
            sendLine(R"({"cmd":"quit"})");
            if (WaitForSingleObject(process_, 3000) != WAIT_OBJECT_0) {
                TerminateProcess(process_, 1);
                WaitForSingleObject(process_, 3000);
            }
        }
        // The reader ends once the child's end of the standard output pipe is closed.
        if (stdinWrite_ != nullptr) {
            CloseHandle(stdinWrite_);
            stdinWrite_ = nullptr;
        }
        if (reader_.joinable()) {
            reader_.join();
        }
        closeHandles();
    }

private:
    // Reads the standard output line by line until the pipe ends, and keeps every line.
    void drainStdout()
    {
        std::string line;
        char c = 0;
        DWORD read = 0;
        while (ReadFile(stdoutRead_, &c, 1, &read, nullptr) && read == 1) {
            if (c == '\n') {
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();
                }
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    lines_.push_back(line);
                }
                changed_.notify_all();
                line.clear();
            } else {
                line.push_back(c);
            }
        }
        {
            std::lock_guard<std::mutex> lock(mutex_);
            ended_ = true;
        }
        changed_.notify_all();
    }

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
    std::thread reader_;
    uint16_t port_ = 0;
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::vector<std::string> lines_;
    bool ended_ = false;
};

std::string wsUrl(uint16_t port)
{
    return "ws://127.0.0.1:" + std::to_string(port) + "/api/websocket";
}

}  // namespace

TEST(ha_transport_connects_authenticates_and_exchanges_text_messages)
{
    initApartment();
    const std::filesystem::path script = findServerScript();
    CHECK(!script.empty());
    if (script.empty()) {
        return;
    }
    NodeHaServer node;
    const NodeHaServer::Start started = node.start(script);
    if (started == NodeHaServer::Start::NotInstalled) {
        MISSING_TOOL("ha_transport: node is not on PATH, so the server checks were skipped");
        return;
    }
    CHECK(started == NodeHaServer::Start::Started);
    if (started != NodeHaServer::Start::Started) {
        return;
    }

    EventLog log;
    WebSocketTransport transport;
    transport.setSink(&log);
    transport.open(1, wsUrl(node.port()));
    CHECK(log.waitUntil([](const std::vector<TransportEvent>& e) { return hasOpened(e, 1); }, 10s));
    CHECK(log.waitUntil([](const std::vector<TransportEvent>& e) {
        return receivedContaining(e, 1, "\"type\":\"auth_required\"");
    }, 10s));

    // The token is sent as a text message; the answer is a whole text message too.
    transport.send(1, R"({"type":"auth","access_token":"tv-ha-test-token"})");
    CHECK(log.waitUntil([](const std::vector<TransportEvent>& e) {
        return receivedContaining(e, 1, "\"type\":\"auth_ok\"");
    }, 10s));
    transport.send(1, R"({"id":1,"type":"get_states"})");
    CHECK(log.waitUntil([](const std::vector<TransportEvent>& e) {
        return receivedContaining(e, 1, "\"id\":1,\"type\":\"result\",\"success\":true");
    }, 10s));

    // After close(), nothing more is delivered for the connection.
    transport.close(1);
    log.markCloseCalled();
    std::this_thread::sleep_for(200ms);
    CHECK_EQ(log.lateEvents(), 0);
    node.stop();
}

TEST(ha_transport_answers_a_server_ping_with_a_pong)
{
    initApartment();
    const std::filesystem::path script = findServerScript();
    CHECK(!script.empty());
    if (script.empty()) {
        return;
    }
    NodeHaServer node;
    const NodeHaServer::Start started = node.start(script);
    if (started == NodeHaServer::Start::NotInstalled) {
        MISSING_TOOL("ha_transport: node is not on PATH, so the server checks were skipped");
        return;
    }
    CHECK(started == NodeHaServer::Start::Started);
    if (started != NodeHaServer::Start::Started) {
        return;
    }

    EventLog log;
    WebSocketTransport transport;
    transport.setSink(&log);
    transport.open(1, wsUrl(node.port()));
    CHECK(log.waitUntil([](const std::vector<TransportEvent>& e) { return hasOpened(e, 1); }, 10s));
    transport.send(1, R"({"type":"auth","access_token":"tv-ha-test-token"})");
    CHECK(log.waitUntil([](const std::vector<TransportEvent>& e) {
        return receivedContaining(e, 1, "\"type\":\"auth_ok\"");
    }, 10s));

    // The server pings the socket; the socket answers with a pong, which the server counts and prints.
    CHECK(node.sendLine(R"({"cmd":"ping"})"));
    CHECK(node.waitForLine([](const std::string& line) { return line == "pong 1"; }, 10s).has_value());
    transport.close(1);
    node.stop();
}

TEST(ha_transport_refused_port_reports_unreachable)
{
    initApartment();
    EventLog log;
    WebSocketTransport transport;
    transport.setSink(&log);

    // Port 1 has no listener on loopback, so the connection is refused.
    transport.open(1, "ws://127.0.0.1:1/api/websocket");
    CHECK(log.waitUntil([](const std::vector<TransportEvent>& e) { return hasClosed(e, 1); }, 10s));
    CHECK(closedError(log.snapshot(), 1) == std::optional<std::string>("unreachable"));
    transport.close(1);
}

TEST(ha_transport_invalid_host_name_reports_unreachable_at_once)
{
    initApartment();
    EventLog log;
    WebSocketTransport transport;
    transport.setSink(&log);

    // The URI rejects a host name with spaces before any connect starts, so the report is immediate.
    transport.open(1, "ws://bad host name:8123/api/websocket");
    CHECK(closedError(log.snapshot(), 1) == std::optional<std::string>("unreachable"));
    transport.close(1);
}

TEST(ha_transport_send_on_an_unknown_connection_is_ignored)
{
    initApartment();
    EventLog log;
    WebSocketTransport transport;
    transport.setSink(&log);

    transport.send(7, R"({"type":"ping"})");
    transport.close(7);
    std::this_thread::sleep_for(100ms);
    CHECK_EQ(log.snapshot().size(), static_cast<size_t>(0));
}

TEST(ha_transport_close_cancels_a_pending_connect_and_delivers_nothing_after)
{
    initApartment();
    EventLog log;
    WebSocketTransport transport;
    transport.setSink(&log);

    // A non-routable address: the connect would normally hang until its timeout.
    transport.open(1, "ws://10.255.255.1:8123/api/websocket");
    transport.close(1);
    log.markCloseCalled();
    std::this_thread::sleep_for(300ms);
    CHECK_EQ(log.lateEvents(), 0);
}

TEST(ha_transport_destruction_with_connections_pending_is_clean)
{
    initApartment();
    EventLog log;
    {
        WebSocketTransport transport;
        transport.setSink(&log);
        transport.open(1, "ws://10.255.255.1:8123/api/websocket");
        transport.open(2, "ws://127.0.0.1:1/api/websocket");
        transport.send(1, R"({"type":"auth","access_token":"tv-ha-test-token"})");
        // The transport is destroyed with one connect pending and one refused.
    }
    // Destruction closed everything, so no event can arrive after it returned.
    log.markCloseCalled();
    std::this_thread::sleep_for(300ms);
    CHECK_EQ(log.lateEvents(), 0);
}

namespace {

// A loopback listener that accepts connections and never answers them, so a connect to it stays pending. Winsock runs
// for its lifetime. The accepted socket is the client's end, as the server sees it.
class SilentServer {
public:
    enum class PeerEnd { Closed, TimedOut, Failed };

    SilentServer()
    {
        WSADATA data{};
        wsaStarted_ = WSAStartup(MAKEWORD(2, 2), &data) == 0;
        listener_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (listener_ == INVALID_SOCKET) {
            return;
        }
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;
        int length = sizeof(address);
        if (bind(listener_, reinterpret_cast<sockaddr*>(&address), sizeof(address)) != 0 || listen(listener_, 1) != 0 ||
            getsockname(listener_, reinterpret_cast<sockaddr*>(&address), &length) != 0) {
            return;
        }
        port_ = ntohs(address.sin_port);
    }

    ~SilentServer()
    {
        if (accepted_ != INVALID_SOCKET) {
            closesocket(accepted_);
        }
        if (listener_ != INVALID_SOCKET) {
            closesocket(listener_);
        }
        if (wsaStarted_) {
            WSACleanup();
        }
    }

    SilentServer(const SilentServer&) = delete;
    SilentServer& operator=(const SilentServer&) = delete;

    bool ready() const { return listener_ != INVALID_SOCKET && port_ != 0; }
    uint16_t port() const { return port_; }

    // Accepts the next connection, waiting up to the timeout.
    bool acceptConnection(std::chrono::milliseconds timeout)
    {
        if (!waitReadable(listener_, timeout)) {
            return false;
        }
        accepted_ = accept(listener_, nullptr, nullptr);
        return accepted_ != INVALID_SOCKET;
    }

    // Reads the request headers of the accepted connection, until the blank line or the timeout.
    bool readHeaders(std::string& received, std::chrono::milliseconds timeout)
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        while (received.find("\r\n\r\n") == std::string::npos) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
            if (left.count() <= 0 || !waitReadable(accepted_, left)) {
                return false;
            }
            char buffer[1024];
            const int count = recv(accepted_, buffer, sizeof(buffer), 0);
            if (count <= 0) {
                return false;
            }
            received.append(buffer, static_cast<std::size_t>(count));
        }
        return true;
    }

    // Reads until the client ends its side of the accepted connection. A reset counts as an end too.
    PeerEnd waitForPeerEnd(std::chrono::milliseconds timeout)
    {
        const auto deadline = std::chrono::steady_clock::now() + timeout;
        for (;;) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now());
            if (left.count() <= 0 || !waitReadable(accepted_, left)) {
                return PeerEnd::TimedOut;
            }
            char buffer[1024];
            const int count = recv(accepted_, buffer, sizeof(buffer), 0);
            if (count == 0) {
                return PeerEnd::Closed;
            }
            if (count < 0) {
                return WSAGetLastError() == WSAECONNRESET ? PeerEnd::Closed : PeerEnd::Failed;
            }
        }
    }

private:
    static bool waitReadable(SOCKET socket, std::chrono::milliseconds timeout)
    {
        fd_set readable{};
        readable.fd_count = 1;
        readable.fd_array[0] = socket;
        timeval wait{};
        wait.tv_sec = static_cast<long>(timeout.count() / 1000);
        wait.tv_usec = static_cast<long>((timeout.count() % 1000) * 1000);
        return select(0, &readable, nullptr, nullptr, &wait) == 1;
    }

    bool wsaStarted_ = false;
    SOCKET listener_ = INVALID_SOCKET;
    SOCKET accepted_ = INVALID_SOCKET;
    uint16_t port_ = 0;
};

// The HRESULT of a WinHTTP error code, as the transport receives it.
int32_t winHttpHResult(DWORD code)
{
    return static_cast<int32_t>(HRESULT_FROM_WIN32(code));
}

}  // namespace

TEST(ha_transport_close_ends_a_connect_the_server_never_answers)
{
    initApartment();
    SilentServer server;
    CHECK(server.ready());
    if (!server.ready()) {
        return;
    }

    EventLog log;
    WebSocketTransport transport;
    transport.setSink(&log);
    transport.open(1, wsUrl(server.port()));
    // The accepted connection gets the upgrade request and no answer, so the connect is pending.
    CHECK(server.acceptConnection(10s));
    std::string request;
    CHECK(server.readHeaders(request, 10s));
    CHECK(request.find("GET /api/websocket") != std::string::npos);

    transport.close(1);
    log.markCloseCalled();
    // The close ends the client's side: the server sees the connection end, well before any connect timeout.
    CHECK(server.waitForPeerEnd(10s) == SilentServer::PeerEnd::Closed);
    std::this_thread::sleep_for(300ms);
    CHECK_EQ(log.lateEvents(), 0);
}

TEST(ha_transport_maps_websocket_failures_to_transport_codes)
{
    using telaviva::webSocketFailureCode;
    // Failures before the socket opened.
    CHECK_EQ(webSocketFailureCode(std::nullopt, false), std::string("unreachable"));
    CHECK_EQ(webSocketFailureCode(winHttpHResult(12029), false), std::string("unreachable"));   // cannot connect
    CHECK_EQ(webSocketFailureCode(winHttpHResult(12007), false), std::string("host_not_found")); // name not resolved
    CHECK_EQ(webSocketFailureCode(winHttpHResult(12169), false), std::string("tls_untrusted")); // invalid certificate
    CHECK_EQ(webSocketFailureCode(winHttpHResult(12038), false), std::string("tls_untrusted")); // common name
    CHECK_EQ(webSocketFailureCode(winHttpHResult(12045), false), std::string("tls_untrusted")); // invalid authority
    CHECK_EQ(webSocketFailureCode(winHttpHResult(12157), false), std::string("tls_failed"));    // secure channel
    CHECK_EQ(webSocketFailureCode(winHttpHResult(12175), false), std::string("tls_failed"));    // secure failure
    // After the socket opened, the same failures end the connection as closed.
    CHECK_EQ(webSocketFailureCode(std::nullopt, true), std::string("closed"));
    CHECK_EQ(webSocketFailureCode(winHttpHResult(12029), true), std::string("closed"));
}
