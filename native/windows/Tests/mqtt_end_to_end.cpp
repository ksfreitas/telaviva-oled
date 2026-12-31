// End-to-end MQTT checks for Windows (SC-006, SC-007, SC-009, SC-011; plan T061 and T063).
//
// Runs headless: the real Rust core through its C ABI, the real MqttDriver with the monotonic
// interrupt clock and the thread-pool timer, the real StreamSocket transport, and
// tools/tests/mqtt-test-server.mjs on 127.0.0.1. No window is created and TelaViva.exe is never
// started. Every wait is bounded. The credentials, topics and sensor names are throwaway values:
// none is printed, and the core diagnostics of every test are checked for them when it ends.
#include "TestHarness.h"

#include "Platform/CoreBridge.h"
#include "Platform/JsonCodec.h"
#include "Platform/MqttApi.h"
#include "Platform/MqttDriver.h"
#include "Platform/Scheduler.h"
#include "Platform/SensorSettings.h"
#include "Platform/StreamSocketTransport.h"

#include <telaviva_core.h>

#include <windows.h>
#include <objbase.h>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#pragma comment(lib, "ole32.lib")

namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using telaviva::MqttBrowseSnapshot;
using telaviva::MqttConnection;
using telaviva::MqttDriver;
using telaviva::PresenceSource;
using telaviva::SensorItem;
using telaviva::SensorKind;
using telaviva::SensorServerSettings;
using telaviva::SensorSettings;
using telaviva::SensorStatus;
using telaviva::SensorValueSnapshot;
using telaviva::Snapshot;

// Throwaway values for this check only. They are distinctive, so a leak into the diagnostics is easy to see.
constexpr const char* kHost = "127.0.0.1";
constexpr const char* kUser = "tv-e2e-user-5c1d";
constexpr const char* kPassword = "tv-e2e-pass-8b27-throwaway";
constexpr const char* kWrongPassword = "tv-e2e-wrong-0f3e-throwaway";
constexpr const char* kLuxTopic = "e2e-lab/lux-7f3a";
constexpr const char* kLuxAvailability = "e2e-lab/lux-7f3a/avail";
constexpr const char* kDeskTopic = "e2e-lab/desk-9b0e";
constexpr const char* kDeskAvailability = "e2e-lab/desk-9b0e/avail";
constexpr const char* kLuxName = "E2E lux 7f3a";
constexpr const char* kDeskName = "E2E desk 9b0e";

double secondsSince(Clock::time_point since)
{
    return std::chrono::duration<double>(Clock::now() - since).count();
}

std::chrono::milliseconds remainingUntil(Clock::time_point until)
{
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - Clock::now());
    return left.count() > 0 ? left : std::chrono::milliseconds(0);
}

// Makes this thread a multithreaded apartment, as mqtt_transport does.
void initApartment()
{
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
}

std::string utf8Of(const std::wstring& text)
{
    if (text.empty()) {
        return std::string();
    }
    const int length = static_cast<int>(text.size());
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr);
    if (size <= 0) {
        return std::string();
    }
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), length, out.data(), size, nullptr, nullptr);
    return out;
}

// The test values are ASCII, so a plain widening is exact.
std::wstring wideOf(const std::string& text)
{
    return std::wstring(text.begin(), text.end());
}

std::string readText(const std::filesystem::path& path)
{
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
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

// ---------------------------------------------------------------------------
// The Node test server
// ---------------------------------------------------------------------------

struct ServerLine {
    Clock::time_point at;
    std::string text;
};

// Shared with the reader threads, so a thread never touches the server object.
struct ServerIo {
    std::mutex mutex;
    std::condition_variable changed;
    std::vector<ServerLine> lines;
    std::string errorText;
    bool stdoutEnded = false;
};

void addLine(ServerIo& io, std::string text)
{
    std::lock_guard<std::mutex> lock(io.mutex);
    io.lines.push_back(ServerLine{Clock::now(), std::move(text)});
    io.changed.notify_all();
}

// Reads standard output until the pipe ends, recording each complete line. A chatty server never blocks.
void readStdout(std::shared_ptr<ServerIo> io, HANDLE pipe)
{
    std::string partial;
    char chunk[512];
    for (;;) {
        DWORD count = 0;
        if (!ReadFile(pipe, chunk, sizeof(chunk), &count, nullptr) || count == 0) {
            break;
        }
        for (DWORD i = 0; i < count; ++i) {
            if (chunk[i] == '\n') {
                if (!partial.empty() && partial.back() == '\r') {
                    partial.pop_back();
                }
                addLine(*io, partial);
                partial.clear();
            } else {
                partial.push_back(chunk[i]);
            }
        }
    }
    if (!partial.empty()) {
        addLine(*io, partial);
    }
    {
        std::lock_guard<std::mutex> lock(io->mutex);
        io->stdoutEnded = true;
    }
    io->changed.notify_all();
    CloseHandle(pipe);
}

// Collects standard error; the server writes "bad command" or "error: client published" there.
void readStderr(std::shared_ptr<ServerIo> io, HANDLE pipe)
{
    char chunk[512];
    for (;;) {
        DWORD count = 0;
        if (!ReadFile(pipe, chunk, sizeof(chunk), &count, nullptr) || count == 0) {
            break;
        }
        std::lock_guard<std::mutex> lock(io->mutex);
        io->errorText.append(chunk, count);
    }
    CloseHandle(pipe);
}

// One Node test server on loopback. Its standard input takes the JSON commands, and two reader threads
// keep its output pipes drained.
class E2eServer {
public:
    enum class Start { Started, NotInstalled, Failed };

    struct Options {
        std::string username;
        std::string password;
        bool denyWildcard = false;
        // Serve TLS with this certificate and key. Both or neither.
        std::filesystem::path tlsCert;
        std::filesystem::path tlsKey;
    };

    E2eServer() = default;
    ~E2eServer() { stop(); }

    E2eServer(const E2eServer&) = delete;
    E2eServer& operator=(const E2eServer&) = delete;

    // Port 0 picks a free port; a fixed port restarts the server where it was.
    Start start(const std::filesystem::path& script, uint16_t fixedPort, const Options& options);

    uint16_t port() const { return port_; }

    bool sendLine(const std::string& line)
    {
        if (stdinWrite_ == nullptr) {
            return false;
        }
        const std::string text = line + "\n";
        DWORD written = 0;
        return WriteFile(stdinWrite_, text.data(), static_cast<DWORD>(text.size()), &written, nullptr) != FALSE &&
               written == text.size();
    }

    bool publish(const std::string& topic, const std::string& payload, bool retain)
    {
        return sendLine("{\"cmd\":\"publish\",\"topic\":" + telaviva::jsonQuote(topic) +
                        ",\"payload\":" + telaviva::jsonQuote(payload) +
                        ",\"retain\":" + (retain ? "true" : "false") + "}");
    }

    // Sends quit and waits for the exit. Returns the exit code, or -1 when the server had to be killed.
    int quit(std::chrono::milliseconds timeout)
    {
        if (process_ == nullptr) {
            return -1;
        }
        sendLine(R"({"cmd":"quit"})");
        int code = -1;
        if (WaitForSingleObject(process_, static_cast<DWORD>(timeout.count())) == WAIT_OBJECT_0) {
            DWORD exitCode = 0;
            if (GetExitCodeProcess(process_, &exitCode) != FALSE) {
                code = static_cast<int>(exitCode);
            }
        }
        stop();
        return code;
    }

    // The arrival time of every "connect" line the server printed: one per CONNECT it received.
    std::vector<Clock::time_point> connectTimes() const
    {
        std::vector<Clock::time_point> times;
        if (!io_) {
            return times;
        }
        std::lock_guard<std::mutex> lock(io_->mutex);
        for (const ServerLine& line : io_->lines) {
            if (line.text.compare(0, 8, "connect ") == 0) {
                times.push_back(line.at);
            }
        }
        return times;
    }

    std::string errorText() const
    {
        if (!io_) {
            return std::string();
        }
        std::lock_guard<std::mutex> lock(io_->mutex);
        return io_->errorText;
    }

private:
    // Ends the process if it still runs and joins the readers, which end when the pipes close.
    void stop()
    {
        bool exited = true;
        if (process_ != nullptr) {
            if (WaitForSingleObject(process_, 0) != WAIT_OBJECT_0) {
                TerminateProcess(process_, 1);
            }
            exited = WaitForSingleObject(process_, 5000) == WAIT_OBJECT_0;
            CloseHandle(process_);
            process_ = nullptr;
        }
        if (stdinWrite_ != nullptr) {
            CloseHandle(stdinWrite_);
            stdinWrite_ = nullptr;
        }
        for (std::thread* reader : {&stdoutThread_, &stderrThread_}) {
            if (reader->joinable()) {
                // A reader that cannot end is detached rather than joined forever. It holds its own state.
                if (exited) {
                    reader->join();
                } else {
                    reader->detach();
                }
            }
        }
    }

    std::shared_ptr<ServerIo> io_;
    HANDLE process_ = nullptr;
    HANDLE stdinWrite_ = nullptr;
    std::thread stdoutThread_;
    std::thread stderrThread_;
    uint16_t port_ = 0;
};

E2eServer::Start E2eServer::start(const std::filesystem::path& script, uint16_t fixedPort, const Options& options)
{
    stop();
    io_ = std::make_shared<ServerIo>();
    port_ = 0;

    SECURITY_ATTRIBUTES inheritable{};
    inheritable.nLength = sizeof(inheritable);
    inheritable.bInheritHandle = TRUE;

    HANDLE stdinRead = nullptr;
    HANDLE stdinWrite = nullptr;
    HANDLE stdoutRead = nullptr;
    HANDLE stdoutWrite = nullptr;
    HANDLE stderrRead = nullptr;
    HANDLE stderrWrite = nullptr;
    const auto closePipes = [&] {
        for (HANDLE* handle : {&stdinRead, &stdinWrite, &stdoutRead, &stdoutWrite, &stderrRead, &stderrWrite}) {
            if (*handle != nullptr) {
                CloseHandle(*handle);
                *handle = nullptr;
            }
        }
    };
    if (CreatePipe(&stdinRead, &stdinWrite, &inheritable, 0) == FALSE ||
        CreatePipe(&stdoutRead, &stdoutWrite, &inheritable, 0) == FALSE ||
        CreatePipe(&stderrRead, &stderrWrite, &inheritable, 0) == FALSE) {
        closePipes();
        return Start::Failed;
    }
    // The parent's ends must not be inherited, or the child would keep them open.
    SetHandleInformation(stdinWrite, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(stdoutRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(stderrRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = stdinRead;
    startup.hStdOutput = stdoutWrite;
    startup.hStdError = stderrWrite;

    std::wstring commandLine = L"node.exe \"" + script.wstring() + L"\" --host 127.0.0.1 --port " +
                               std::to_wstring(fixedPort);
    if (!options.username.empty()) {
        commandLine += L" --username " + wideOf(options.username);
    }
    if (!options.password.empty()) {
        commandLine += L" --password " + wideOf(options.password);
    }
    if (options.denyWildcard) {
        commandLine += L" --deny-wildcard";
    }
    if (!options.tlsCert.empty() && !options.tlsKey.empty()) {
        commandLine += L" --tls-cert \"" + options.tlsCert.wstring() + L"\" --tls-key \"" + options.tlsKey.wstring() + L"\"";
    }

    PROCESS_INFORMATION info{};
    const BOOL created = CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW,
                                        nullptr, nullptr, &startup, &info);
    const DWORD error = created != FALSE ? 0 : GetLastError();
    // The child holds its own copies of these three; the parent keeps none of them.
    CloseHandle(stdinRead);
    CloseHandle(stdoutWrite);
    CloseHandle(stderrWrite);
    if (created == FALSE) {
        CloseHandle(stdinWrite);
        CloseHandle(stdoutRead);
        CloseHandle(stderrRead);
        return error == ERROR_FILE_NOT_FOUND ? Start::NotInstalled : Start::Failed;
    }
    CloseHandle(info.hThread);
    process_ = info.hProcess;
    stdinWrite_ = stdinWrite;
    stdoutThread_ = std::thread(readStdout, io_, stdoutRead);
    stderrThread_ = std::thread(readStderr, io_, stderrRead);

    // The server prints "listening <port>" once it accepts connections.
    const std::string prefix = "listening ";
    unsigned long found = 0;
    {
        std::unique_lock<std::mutex> lock(io_->mutex);
        io_->changed.wait_for(lock, 10s, [&] {
            for (const ServerLine& line : io_->lines) {
                if (line.text.compare(0, prefix.size(), prefix) == 0) {
                    found = std::strtoul(line.text.c_str() + prefix.size(), nullptr, 10);
                    return true;
                }
            }
            return io_->stdoutEnded;
        });
    }
    if (found == 0 || found > 65535) {
        stop();
        return Start::Failed;
    }
    port_ = static_cast<uint16_t>(found);
    return Start::Started;
}

// Starts the test server. A missing node skips the test, as in mqtt_transport; any other failure fails it.
bool launchServer(E2eServer& server, uint16_t port, const E2eServer::Options& options)
{
    const std::filesystem::path script = findServerScript();
    CHECK(!script.empty());
    if (script.empty()) {
        return false;
    }
    const E2eServer::Start started = server.start(script, port, options);
    if (started == E2eServer::Start::NotInstalled) {
        MISSING_TOOL("mqtt_e2e: node is not on PATH, so the end-to-end checks were skipped");
        return false;
    }
    CHECK(started == E2eServer::Start::Started);
    return started == E2eServer::Start::Started;
}

// Quit must exit 0: the server exits 1 when a client sent a PUBLISH, and it writes "bad command" for
// any stdin line it cannot parse, so neither may appear.
void expectCleanQuit(E2eServer& server)
{
    const int code = server.quit(5s);
    CHECK_EQ(code, 0);
    const std::string errors = server.errorText();
    CHECK(errors.find("client published") == std::string::npos);
    CHECK(errors.find("bad command") == std::string::npos);
}

// ---------------------------------------------------------------------------
// A self-signed certificate for the TLS check
// ---------------------------------------------------------------------------

// The openssl on PATH, or Git's copy. PATH is searched entry by entry, so a file in the working folder is never run.
std::optional<std::filesystem::path> findOpenssl()
{
    wchar_t* pathValue = nullptr;
    size_t length = 0;
    if (_wdupenv_s(&pathValue, &length, L"PATH") == 0 && pathValue != nullptr) {
        const std::wstring path(pathValue);
        std::free(pathValue);
        std::size_t start = 0;
        while (start <= path.size()) {
            std::size_t end = path.find(L';', start);
            if (end == std::wstring::npos) {
                end = path.size();
            }
            if (end > start) {
                const std::filesystem::path candidate = std::filesystem::path(path.substr(start, end - start)) / L"openssl.exe";
                std::error_code ec;
                if (std::filesystem::exists(candidate, ec)) {
                    return candidate;
                }
            }
            start = end + 1;
        }
    }
    const std::filesystem::path gitCopy = L"C:\\Program Files\\Git\\usr\\bin\\openssl.exe";
    std::error_code ec;
    if (std::filesystem::exists(gitCopy, ec)) {
        return gitCopy;
    }
    return std::nullopt;
}

// Runs a console program with its output discarded and waits for it. True when it exits with 0 within a minute.
bool runQuietly(std::wstring commandLine)
{
    SECURITY_ATTRIBUTES inheritable{};
    inheritable.nLength = sizeof(inheritable);
    inheritable.bInheritHandle = TRUE;
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &inheritable,
                             OPEN_EXISTING, 0, nullptr);
    if (nul == INVALID_HANDLE_VALUE) {
        return false;
    }
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = nul;
    startup.hStdOutput = nul;
    startup.hStdError = nul;
    PROCESS_INFORMATION info{};
    const BOOL created = CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                        nullptr, &startup, &info);
    CloseHandle(nul);
    if (created == FALSE) {
        return false;
    }
    CloseHandle(info.hThread);
    bool ok = false;
    if (WaitForSingleObject(info.hProcess, 60000) == WAIT_OBJECT_0) {
        DWORD code = 1;
        ok = GetExitCodeProcess(info.hProcess, &code) != FALSE && code == 0;
    } else {
        TerminateProcess(info.hProcess, 1);
    }
    CloseHandle(info.hProcess);
    return ok;
}

// A self-signed certificate for 127.0.0.1, made with openssl in a folder of its own. The folder, the key and the
// certificate are removed when the object goes, so the key is never kept.
class SelfSignedCertificate {
public:
    enum class Result { Made, ToolMissing, Failed };

    SelfSignedCertificate()
        : dir_(std::filesystem::temp_directory_path() / (L"telaviva-e2e-tls-" + std::to_wstring(GetTickCount64()))),
          cert_(dir_ / L"cert.pem"),
          key_(dir_ / L"key.pem")
    {
    }

    ~SelfSignedCertificate()
    {
        std::error_code ignored;
        std::filesystem::remove_all(dir_, ignored);
    }

    SelfSignedCertificate(const SelfSignedCertificate&) = delete;
    SelfSignedCertificate& operator=(const SelfSignedCertificate&) = delete;

    Result make()
    {
        const std::optional<std::filesystem::path> openssl = findOpenssl();
        if (!openssl) {
            return Result::ToolMissing;
        }
        std::error_code ec;
        std::filesystem::create_directories(dir_, ec);
        if (ec) {
            return Result::Failed;
        }
        const std::wstring command = L"\"" + openssl->wstring() + L"\" req -x509 -newkey rsa:2048 -nodes -days 2 -keyout \"" +
                                     key_.wstring() + L"\" -out \"" + cert_.wstring() +
                                     L"\" -subj \"/CN=127.0.0.1\" -addext \"subjectAltName=IP:127.0.0.1\"";
        return runQuietly(command) ? Result::Made : Result::Failed;
    }

    const std::filesystem::path& cert() const { return cert_; }
    const std::filesystem::path& key() const { return key_; }

private:
    std::filesystem::path dir_;
    std::filesystem::path cert_;
    std::filesystem::path key_;
};

// ---------------------------------------------------------------------------
// The Rust core through its C ABI
// ---------------------------------------------------------------------------

// C linkage, so the name is unique across the test binary: CoreBridge.cpp has its own onSnapshotReady.
extern "C" void e2eSnapshotReady(uint64_t, void*) {}

// Frees a core buffer on every exit path.
struct OwnedBuffer {
    TvBuffer buffer{nullptr, 0};

    ~OwnedBuffer()
    {
        if (buffer.data != nullptr) {
            tv_buffer_free(&buffer);
        }
    }

    std::string text() const
    {
        return buffer.data == nullptr ? std::string() : std::string(reinterpret_cast<const char*>(buffer.data), buffer.len);
    }
};

// One core with its own settings file. Calls are serialized here, as CoreBridge serializes them.
class E2eCore {
public:
    explicit E2eCore(const std::filesystem::path& configFile)
    {
        const std::string options = "{\"config_path\":" + telaviva::jsonQuote(utf8Of(configFile.wstring())) +
                                    ",\"os_locale\":\"en-US\"}";
        TvCore* created = nullptr;
        if (tv_create(TV_CORE_ABI_VERSION, reinterpret_cast<const uint8_t*>(options.data()), options.size(),
                      &e2eSnapshotReady, nullptr, &created) == TV_OK) {
            core_ = created;
        }
    }

    ~E2eCore()
    {
        if (core_ != nullptr) {
            tv_shutdown(core_);
            tv_destroy(core_);
        }
    }

    E2eCore(const E2eCore&) = delete;
    E2eCore& operator=(const E2eCore&) = delete;

    bool open() const { return core_ != nullptr; }

    int32_t submit(const std::string& json)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (core_ == nullptr) {
            return TV_CLOSED;
        }
        return tv_submit(core_, reinterpret_cast<const uint8_t*>(json.data()), json.size());
    }

    // The snapshot as the core writes it, or empty when the call fails.
    std::string snapshotText()
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (core_ == nullptr) {
            return std::string();
        }
        OwnedBuffer owned;
        if (tv_snapshot(core_, &owned.buffer) != TV_OK) {
            return std::string();
        }
        return owned.text();
    }

    // The pending diagnostic lines, oldest first. A batch that does not parse fails the check.
    std::vector<std::string> drainDiagnostics()
    {
        std::string json;
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (core_ == nullptr) {
                return {};
            }
            OwnedBuffer owned;
            if (tv_diagnostics_drain(core_, &owned.buffer) != TV_OK) {
                return {};
            }
            json = owned.text();
        }
        if (json.empty() || json == "[]") {
            return {};
        }
        try {
            return telaviva::CoreBridge::parseDiagnosticLines(json);
        } catch (const std::exception&) {
            CHECK(false);
            return {};
        }
    }

private:
    std::mutex mutex_;
    TvCore* core_ = nullptr;
};

// presence_dimmed is written in each monitor of the snapshot. Dimmed when any monitor is; Missing when the key is absent.
enum class Dim { Normal, Dimmed, Missing };

Dim dimState(const std::string& raw)
{
    const std::string key = "\"presence_dimmed\"";
    Dim result = Dim::Missing;
    for (std::size_t at = raw.find(key); at != std::string::npos; at = raw.find(key, at + key.size())) {
        std::size_t i = at + key.size();
        while (i < raw.size() && (raw[i] == ' ' || raw[i] == ':' || raw[i] == '\t')) {
            ++i;
        }
        if (raw.compare(i, 4, "true") == 0) {
            return Dim::Dimmed;
        }
        if (raw.compare(i, 5, "false") == 0) {
            result = Dim::Normal;
        }
    }
    return result;
}

// One read of the core: the parsed snapshot as the app sees it, and what the raw text says about dimming.
struct Look {
    bool parsed = false;
    Snapshot snap;
    Dim dim = Dim::Missing;
};

const SensorValueSnapshot* findValue(const Look& look, const char* id)
{
    if (!look.parsed) {
        return nullptr;
    }
    for (const SensorValueSnapshot& value : look.snap.sensors.values) {
        if (value.id == id) {
            return &value;
        }
    }
    return nullptr;
}

bool okNumber(const Look& look, const char* id, double want)
{
    const SensorValueSnapshot* value = findValue(look, id);
    return value != nullptr && value->status == SensorStatus::Ok && value->number && *value->number == want;
}

bool statusIs(const Look& look, const char* id, SensorStatus status)
{
    const SensorValueSnapshot* value = findValue(look, id);
    return value != nullptr && value->status == status;
}

// The last message was not usable: the status is invalid and the sensor holds no value at all.
bool invalidWithoutValue(const Look& look, const char* id)
{
    const SensorValueSnapshot* value = findValue(look, id);
    return value != nullptr && value->status == SensorStatus::Invalid && !value->number && !value->flag;
}

// A retained absence: the sensor reads false, but the message is not live.
bool retainedAbsence(const Look& look, const char* id)
{
    const SensorValueSnapshot* value = findValue(look, id);
    return value != nullptr && value->status == SensorStatus::Ok && value->flag && !*value->flag && !value->live;
}

bool connectionIs(const Look& look, MqttConnection connection)
{
    return look.parsed && look.snap.sensors.connection == connection;
}

bool connectedLook(const Look& look) { return connectionIs(look, MqttConnection::Connected); }

bool disconnectedLook(const Look& look) { return connectionIs(look, MqttConnection::Disconnected); }

bool presenceIs(const Look& look, const char* state)
{
    return look.parsed && look.snap.presence.state == state;
}

bool errorIs(const Look& look, const char* code)
{
    return look.parsed && look.snap.sensors.error && *look.snap.sensors.error == code;
}

bool dimNormal(const Look& look) { return look.dim == Dim::Normal; }

bool lockIdle(const Look& look)
{
    return look.parsed && !look.snap.lock.requested && look.snap.lock.stage == "idle";
}

bool followingSensor(const Look& look, const char* monitorId)
{
    if (!look.parsed) {
        return false;
    }
    for (const auto& monitor : look.snap.monitors) {
        if (monitor.id == monitorId) {
            return monitor.followActive == "sensor";
        }
    }
    return false;
}

bool lux142(const Look& look) { return okNumber(look, "lux", 142.0); }

// The diagnostics must hold none of the address, the user name, the passwords, the topics or the sensor names.
// A failure names the kind of leak, never the value.
void checkNoSecretsIn(const std::vector<std::string>& lines)
{
    struct Secret {
        const char* label;
        const char* value;
    };
    static const Secret secrets[] = {
        {"server address", kHost},          {"user name", kUser},
        {"password", kPassword},            {"wrong password", kWrongPassword},
        {"topic", kLuxTopic},               {"topic", kLuxAvailability},
        {"topic", kDeskTopic},              {"topic", kDeskAvailability},
        {"sensor name", kLuxName},          {"sensor name", kDeskName},
    };
    int leaks = 0;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        for (const Secret& secret : secrets) {
            if (lines[i].find(secret.value) != std::string::npos) {
                std::printf("mqtt_e2e: diagnostic line %zu holds a %s\n", i + 1, secret.label);
                ++leaks;
            }
        }
    }
    CHECK_EQ(leaks, 0);
}

// ---------------------------------------------------------------------------
// Sensor settings, as the app saves them and hands them to the driver
// ---------------------------------------------------------------------------

SensorServerSettings serverFor(uint16_t port)
{
    SensorServerSettings server;
    server.enabled = true;
    server.host = kHost;
    server.port = port;
    server.username = kUser;
    server.tls = false;
    return server;
}

// A numeric sensor: the whole message is the number.
SensorItem luxItem()
{
    SensorItem item;
    item.id = "lux";
    item.name = kLuxName;
    item.kind = SensorKind::Numeric;
    item.topic = kLuxTopic;
    item.field = "";
    item.availabilityTopic = kLuxAvailability;
    return item;
}

// A boolean sensor: "occupied" means present, "clear" means absent.
SensorItem deskItem()
{
    SensorItem item;
    item.id = "desk";
    item.name = kDeskName;
    item.kind = SensorKind::Boolean;
    item.topic = kDeskTopic;
    item.field = "";
    item.availabilityTopic = kDeskAvailability;
    item.present = std::string("occupied");
    item.absent = std::string("clear");
    return item;
}

// Both sensors, with presence from the boolean one and a 1 s absence wait.
SensorSettings sensorsFor(uint16_t port)
{
    SensorSettings sensors;
    sensors.server = serverFor(port);
    sensors.items = {luxItem(), deskItem()};
    sensors.presenceSource = PresenceSource::Sensor;
    sensors.presenceSensorId = std::string("desk");
    sensors.absenceWaitS = 1;
    return sensors;
}

SensorSettings disabledSensors()
{
    SensorSettings sensors = sensorsFor(1883);
    sensors.server.enabled = false;
    return sensors;
}

// ---------------------------------------------------------------------------
// The rig: one core, the real driver, transport, executor and timer
// ---------------------------------------------------------------------------

class E2eRig {
public:
    explicit E2eRig(const std::wstring& name);
    ~E2eRig();

    E2eRig(const E2eRig&) = delete;
    E2eRig& operator=(const E2eRig&) = delete;

    // The settings the app writes when the user saves them: one stable monitor the core can dim, AC power,
    // presence protection and the lock. Then the driver is configured with the same server, password and items.
    void begin(const SensorSettings& settings, const std::string& driverPassword);

    // The user saved another password: the driver is configured again with it.
    void setDriverPassword(const std::string& driverPassword)
    {
        password_ = driverPassword;
        driver_->configure(sensors_.server, password_, sensors_.items);
    }

    // One read of the core. Forwards the snapshot's sensor tick to the driver, as the app does, and drains the diagnostics.
    Look look();

    // Polls until done holds or the timeout passes. Returns whether it held.
    bool waitFor(const std::function<bool(const Look&)>& done, std::chrono::milliseconds timeout);

    // Polls for the duration. Returns false if keep failed for any read.
    bool holdWhile(const std::function<bool(const Look&)>& keep, std::chrono::milliseconds duration);

    void startBrowse(const SensorServerSettings& server, const std::string& browsePassword)
    {
        driver_->browseStart(server, browsePassword);
    }

    void stopBrowse() { driver_->browseStop(); }

    // The browse list as the driver reports it, or nullopt when no answer comes in time.
    std::optional<MqttBrowseSnapshot> browseNow(std::chrono::milliseconds timeout);

    const std::filesystem::path& dir() const { return dir_; }

    void drainNow()
    {
        const std::vector<std::string> lines = core_->drainDiagnostics();
        diagnostics_.insert(diagnostics_.end(), lines.begin(), lines.end());
    }

    const std::vector<std::string>& diagnostics() const { return diagnostics_; }

private:
    void submitChecked(const std::string& json)
    {
        CHECK(core_->submit(json) == TV_OK);
    }

    void forwardTick(const Snapshot& snap);

    std::filesystem::path dir_;
    std::unique_ptr<E2eCore> core_;
    telaviva::ThreadpoolScheduler scheduler_;
    telaviva::UnbiasedInterruptClock clock_;
    std::unique_ptr<telaviva::CoreMqttApi> api_;
    std::unique_ptr<telaviva::StreamSocketTransport> transport_;
    std::unique_ptr<telaviva::SerialExecutor> executor_;
    std::unique_ptr<MqttDriver> driver_;
    SensorSettings sensors_;
    std::string password_;
    std::vector<std::string> diagnostics_;
};

E2eRig::E2eRig(const std::wstring& name)
    : dir_(std::filesystem::temp_directory_path() /
           (L"telaviva-e2e-" + name + L"-" + std::to_wstring(GetTickCount64())))
{
    std::error_code ignored;
    std::filesystem::create_directories(dir_, ignored);
    core_ = std::make_unique<E2eCore>(dir_ / L"config.json");
    CHECK(core_->open());
    api_ = std::make_unique<telaviva::CoreMqttApi>();
    transport_ = std::make_unique<telaviva::StreamSocketTransport>();
    executor_ = std::make_unique<telaviva::SerialExecutor>();
    E2eCore* core = core_.get();
    driver_ = std::make_unique<MqttDriver>(*api_, *transport_, *executor_, scheduler_, clock_,
                                           [core](const std::string& json) { static_cast<void>(core->submit(json)); });
}

E2eRig::~E2eRig()
{
    // The order SensorService uses: close the sessions and stop the timers, stop the transport delivering,
    // let the executor finish its queued work, then drop the driver, the transport and the API.
    if (driver_) {
        driver_->shutdown();
    }
    if (transport_) {
        transport_->setSink(nullptr);
    }
    executor_.reset();
    driver_.reset();
    transport_.reset();
    api_.reset();
    if (core_) {
        drainNow();
        core_.reset();
    }
    // Every line the core wrote in this test, including those drained at shutdown.
    checkNoSecretsIn(diagnostics_);
    std::error_code ignored;
    std::filesystem::remove_all(dir_, ignored);
}

void E2eRig::begin(const SensorSettings& settings, const std::string& driverPassword)
{
    sensors_ = settings;
    password_ = driverPassword;
    submitChecked(R"({"type":"monitor_discovered","monitor":{"id":"m1","name":"m1","identity_status":"stable","connection_path":"usb","brightness":{"supported":true,"value":50,"raw":50,"min":0,"max":100},"volume":{"supported":false,"value":null,"raw":null,"min":0,"max":100}}})");
    submitChecked(R"({"type":"power","on_battery":false})");
    submitChecked(R"({"type":"update_settings","settings":{"presence_protection_enabled":true,"lock_on_absence":true,"lock_delay_s":5.0,"sensors":)" +
                  telaviva::buildSensorSettingsJson(sensors_) + "}}");
    driver_->configure(sensors_.server, password_, sensors_.items);
}

void E2eRig::forwardTick(const Snapshot& snap)
{
    if (snap.sensors.nextTickInMs) {
        driver_->setSensorTick(static_cast<int64_t>(*snap.sensors.nextTickInMs));
    } else {
        driver_->setSensorTick(std::nullopt);
    }
}

Look E2eRig::look()
{
    Look result;
    const std::string raw = core_->snapshotText();
    result.dim = dimState(raw);
    if (!raw.empty()) {
        try {
            result.snap = telaviva::parseSnapshot(raw);
            result.parsed = true;
        } catch (...) {
            result.parsed = false;
        }
    }
    if (result.parsed) {
        forwardTick(result.snap);
    }
    drainNow();
    return result;
}

bool E2eRig::waitFor(const std::function<bool(const Look&)>& done, std::chrono::milliseconds timeout)
{
    const Clock::time_point deadline = Clock::now() + timeout;
    for (;;) {
        if (done(look())) {
            return true;
        }
        if (Clock::now() >= deadline) {
            return false;
        }
        std::this_thread::sleep_for(20ms);
    }
}

bool E2eRig::holdWhile(const std::function<bool(const Look&)>& keep, std::chrono::milliseconds duration)
{
    const Clock::time_point deadline = Clock::now() + duration;
    bool held = true;
    for (;;) {
        if (!keep(look())) {
            held = false;
        }
        if (Clock::now() >= deadline) {
            return held;
        }
        std::this_thread::sleep_for(20ms);
    }
}

std::optional<MqttBrowseSnapshot> E2eRig::browseNow(std::chrono::milliseconds timeout)
{
    // Shared with the callback, which runs on the executor and may outlive this call.
    struct Answer {
        std::mutex mutex;
        std::condition_variable changed;
        std::optional<MqttBrowseSnapshot> snapshot;
    };
    auto answer = std::make_shared<Answer>();
    driver_->browseList([answer](const MqttBrowseSnapshot& snapshot) {
        std::lock_guard<std::mutex> lock(answer->mutex);
        answer->snapshot = snapshot;
        answer->changed.notify_all();
    });
    std::unique_lock<std::mutex> lock(answer->mutex);
    answer->changed.wait_for(lock, timeout, [&answer] { return answer->snapshot.has_value(); });
    return answer->snapshot;
}

}  // namespace

// ---------------------------------------------------------------------------
// Scenarios (SC-006, SC-007, SC-009, SC-011)
// ---------------------------------------------------------------------------

// Scenario 1: the server stops, the core reports the drop, and the link and the value come back after a restart.
TEST(mqtt_e2e_restart_reconnects_and_the_value_arrives_again)
{
    initApartment();
    E2eServer server;
    if (!launchServer(server, 0, {})) {
        return;
    }
    const uint16_t port = server.port();
    E2eRig rig(L"restart");
    rig.begin(sensorsFor(port), kPassword);
    CHECK(rig.waitFor(connectedLook, 15s));
    server.publish(kLuxTopic, "142", true);
    CHECK(rig.waitFor(lux142, 15s));

    const Clock::time_point stopped = Clock::now();
    expectCleanQuit(server);
    CHECK(rig.waitFor(disconnectedLook, 15s));
    const double downSeconds = secondsSince(stopped);
    std::this_thread::sleep_for(2s);

    CHECK(launchServer(server, port, {}));
    const Clock::time_point restarted = Clock::now();
    CHECK(rig.waitFor(connectedLook, 60s));
    const double connectedSeconds = secondsSince(restarted);
    server.publish(kLuxTopic, "151", true);
    CHECK(rig.waitFor([](const Look& l) { return okNumber(l, "lux", 151.0); }, 60s));
    const double valueSeconds = secondsSince(restarted);
    std::printf("mqtt_e2e restart: disconnected %.1f s after the stop; connected %.1f s and value 151 %.1f s after the restart\n",
                downSeconds, connectedSeconds, valueSeconds);
    CHECK(connectedSeconds <= 60.0);
    CHECK(valueSeconds <= 60.0);
    expectCleanQuit(server);
}

// Scenario 2: a server that stops answering drops the link through the keep-alive, and the link returns after resume.
TEST(mqtt_e2e_stalled_server_drops_the_link_and_recovers_after_resume)
{
    initApartment();
    E2eServer server;
    if (!launchServer(server, 0, {})) {
        return;
    }
    E2eRig rig(L"stall");
    rig.begin(sensorsFor(server.port()), kPassword);
    CHECK(rig.waitFor(connectedLook, 15s));
    server.publish(kLuxTopic, "142", true);
    CHECK(rig.waitFor(lux142, 15s));

    // The server reads and answers nothing. The keep-alive (25 s) and its pong wait (10 s) drop the link.
    const Clock::time_point stalled = Clock::now();
    CHECK(server.sendLine(R"({"cmd":"stall"})"));
    std::optional<std::string> dropError;
    CHECK(rig.waitFor([&dropError](const Look& l) {
        if (!disconnectedLook(l)) {
            return false;
        }
        dropError = l.snap.sensors.error;
        return true;
    }, 50s));
    const double dropSeconds = secondsSince(stalled);
    CHECK(dropError == std::optional<std::string>("closed"));

    const Clock::time_point resumed = Clock::now();
    CHECK(server.sendLine(R"({"cmd":"resume"})"));
    server.publish(kLuxTopic, "160", true);
    CHECK(rig.waitFor(connectedLook, 60s));
    const double connectedSeconds = secondsSince(resumed);
    CHECK(rig.waitFor([](const Look& l) { return okNumber(l, "lux", 160.0); }, 60s));
    const double valueSeconds = secondsSince(resumed);
    std::printf("mqtt_e2e stall: dropped %.1f s after the stall; connected %.1f s and value 160 %.1f s after resume\n",
                dropSeconds, connectedSeconds, valueSeconds);
    expectCleanQuit(server);
}

// Scenario 3: a wrong password reports "auth" and nothing else; the retry waits minutes, so there is no storm.
TEST(mqtt_e2e_wrong_password_reports_auth_without_a_retry_storm)
{
    initApartment();
    E2eServer::Options options;
    options.username = kUser;
    options.password = kPassword;
    E2eServer server;
    if (!launchServer(server, 0, options)) {
        return;
    }
    E2eRig rig(L"auth");
    rig.begin(sensorsFor(server.port()), kWrongPassword);
    CHECK(rig.waitFor([](const Look& l) { return errorIs(l, "auth"); }, 15s));

    const std::vector<Clock::time_point> connects = server.connectTimes();
    CHECK(!connects.empty());
    const Clock::time_point first = connects.empty() ? Clock::now() : connects.front();
    const Clock::time_point windowEnd = first + 10s;
    static_cast<void>(rig.holdWhile([](const Look&) { return true; }, remainingUntil(windowEnd)));
    int attempts = 0;
    for (const Clock::time_point at : server.connectTimes()) {
        if (at >= first && at <= windowEnd) {
            ++attempts;
        }
    }
    std::printf("mqtt_e2e auth: %d CONNECT in the 10 s after the first\n", attempts);
    CHECK(attempts <= 1);

    const Look look = rig.look();
    CHECK(disconnectedLook(look));
    CHECK(!statusIs(look, "lux", SensorStatus::Ok) && !statusIs(look, "desk", SensorStatus::Ok));
    CHECK(presenceIs(look, "unknown"));
    CHECK(look.dim != Dim::Dimmed);
    CHECK(look.parsed && !look.snap.lock.requested);
    expectCleanQuit(server);
}

// Scenario 4: the browse session asks for "#" against a server that refuses it, and the list reports the refusal.
TEST(mqtt_e2e_browse_reports_a_refused_wildcard)
{
    initApartment();
    E2eServer::Options options;
    options.username = kUser;
    options.password = kPassword;
    options.denyWildcard = true;
    E2eServer server;
    if (!launchServer(server, 0, options)) {
        return;
    }
    E2eRig rig(L"browse");
    rig.begin(disabledSensors(), kPassword);
    const Clock::time_point began = Clock::now();
    rig.startBrowse(serverFor(server.port()), kPassword);
    std::optional<MqttBrowseSnapshot> browse;
    const Clock::time_point deadline = Clock::now() + 10s;
    while (Clock::now() < deadline) {
        browse = rig.browseNow(1s);
        if (browse && browse->error) {
            break;
        }
        std::this_thread::sleep_for(100ms);
    }
    rig.stopBrowse();
    CHECK(browse.has_value());
    if (browse) {
        std::printf("mqtt_e2e browse: refusal reported %.1f s after the start\n", secondsSince(began));
        CHECK(browse->error == std::optional<std::string>("subscribe_denied"));
        CHECK(browse->topics.empty());
    }
    expectCleanQuit(server);
}

// Scenario 5: the desk sensor's availability says offline. The sensor is offline and presence is unknown: no dim, no lock.
TEST(mqtt_e2e_offline_availability_never_dims_or_locks)
{
    initApartment();
    E2eServer server;
    if (!launchServer(server, 0, {})) {
        return;
    }
    E2eRig rig(L"offline");
    rig.begin(sensorsFor(server.port()), kPassword);
    CHECK(rig.waitFor(connectedLook, 15s));
    server.publish(kDeskTopic, "occupied", true);
    CHECK(rig.waitFor([](const Look& l) { return presenceIs(l, "present"); }, 10s));

    server.publish(kDeskAvailability, "offline", true);
    CHECK(rig.waitFor([](const Look& l) { return statusIs(l, "desk", SensorStatus::Offline); }, 10s));
    const Look look = rig.look();
    CHECK(presenceIs(look, "unknown"));
    CHECK(look.parsed && look.snap.presence.problem == "sensor_offline");
    CHECK(dimNormal(look));
    CHECK(look.parsed && !look.snap.lock.requested);
    // Longer than the 5 s lock delay: nothing dims, arms or requests a lock.
    CHECK(rig.holdWhile([](const Look& l) { return !presenceIs(l, "absent") && dimNormal(l) && lockIdle(l); }, 7s));
    expectCleanQuit(server);
}

// Scenario 6: a retained absence at launch does not count; a live present and then a live absence both do.
TEST(mqtt_e2e_retained_absence_at_launch_counts_only_after_a_live_message)
{
    initApartment();
    E2eServer server;
    if (!launchServer(server, 0, {})) {
        return;
    }
    // The broker holds the desk sensor's last message from before the launch: "clear".
    CHECK(server.publish(kDeskTopic, "clear", true));
    E2eRig rig(L"retained");
    rig.begin(sensorsFor(server.port()), kPassword);
    CHECK(rig.waitFor(connectedLook, 15s));
    CHECK(rig.waitFor([](const Look& l) { return retainedAbsence(l, "desk"); }, 10s));
    CHECK(rig.holdWhile([](const Look& l) { return presenceIs(l, "unknown") && dimNormal(l) && lockIdle(l); }, 2s));

    server.publish(kDeskTopic, "occupied", true);
    CHECK(rig.waitFor([](const Look& l) { return presenceIs(l, "present") && dimNormal(l); }, 5s));
    server.publish(kDeskTopic, "clear", true);
    CHECK(rig.waitFor([](const Look& l) { return presenceIs(l, "absent") && l.dim == Dim::Dimmed; }, 8s));
    // Positive control for scenarios 5 and 8: the same confirmed absence requests a lock after the 5 s delay,
    // so their "no lock" checks can fail when a lock would be requested.
    CHECK(rig.waitFor([](const Look& l) { return l.parsed && l.snap.lock.requested; }, 12s));
    expectCleanQuit(server);
}

// Scenario 7: 2000 values in a burst. The core neither crashes nor loses the last one.
TEST(mqtt_e2e_chatty_server_last_value_wins)
{
    initApartment();
    E2eServer server;
    if (!launchServer(server, 0, {})) {
        return;
    }
    E2eRig rig(L"chatty");
    rig.begin(sensorsFor(server.port()), kPassword);
    CHECK(rig.waitFor(connectedLook, 15s));

    const Clock::time_point burst = Clock::now();
    bool allSent = true;
    for (int i = 0; i < 2000; ++i) {
        allSent = server.publish(kLuxTopic, std::to_string(i), true) && allSent;
    }
    CHECK(allSent);
    CHECK(rig.waitFor([](const Look& l) { return okNumber(l, "lux", 1999.0); }, 30s));
    std::printf("mqtt_e2e chatty: 2000 values sent; the last one (1999) reached the core %.2f s after the burst\n",
                secondsSince(burst));
    CHECK(connectedLook(rig.look()));
    expectCleanQuit(server);
}

// Scenario 8: the server stops while a monitor follows the lux sensor and presence comes from the desk sensor.
// Nothing dims, and no lock is requested, through the lock delay.
TEST(mqtt_e2e_stopping_the_server_while_following_and_present_never_dims_or_locks)
{
    initApartment();
    E2eServer server;
    if (!launchServer(server, 0, {})) {
        return;
    }
    SensorSettings sensors = sensorsFor(server.port());
    sensors.brightnessEnabled = true;
    telaviva::MonitorSensorSettings monitor;
    monitor.sensorId = std::string("lux");
    monitor.curves["lux"] = {telaviva::SensorCurvePoint{0.0, 10.0}, telaviva::SensorCurvePoint{1000.0, 90.0}};
    sensors.monitors["m1"] = monitor;
    E2eRig rig(L"follow");
    rig.begin(sensors, kPassword);
    CHECK(rig.waitFor(connectedLook, 15s));
    server.publish(kLuxTopic, "500", true);
    server.publish(kDeskTopic, "occupied", true);
    CHECK(rig.waitFor([](const Look& l) {
        return okNumber(l, "lux", 500.0) && presenceIs(l, "present") && followingSensor(l, "m1");
    }, 20s));

    expectCleanQuit(server);
    CHECK(rig.waitFor(disconnectedLook, 10s));
    CHECK(rig.holdWhile([](const Look& l) {
        return !presenceIs(l, "absent") && dimNormal(l) && l.parsed && !l.snap.lock.requested &&
               l.snap.lock.stage != "requested";
    }, 8s));
    const Look look = rig.look();
    CHECK(look.parsed && look.snap.presence.problem == "server_disconnected");
}

// Scenario 9: each server run ends with quit and exit code 0, which shows that no PUBLISH was ever sent.
TEST(mqtt_e2e_each_server_run_exits_zero_after_quit)
{
    initApartment();
    E2eServer server;
    if (!launchServer(server, 0, {})) {
        return;
    }
    E2eRig rig(L"quit");
    rig.begin(sensorsFor(server.port()), kPassword);
    CHECK(rig.waitFor(connectedLook, 15s));
    server.publish(kLuxTopic, "142", true);
    CHECK(rig.waitFor(lux142, 15s));
    CHECK(!server.connectTimes().empty());
    expectCleanQuit(server);
}

// Scenario 10: the diagnostics and the settings file hold no address, user, password, topic or sensor name.
TEST(mqtt_e2e_diagnostics_and_settings_hold_no_secrets)
{
    initApartment();
    E2eServer::Options options;
    options.username = kUser;
    options.password = kPassword;
    E2eServer server;
    if (!launchServer(server, 0, options)) {
        return;
    }
    E2eServer::Options refusing = options;
    refusing.denyWildcard = true;
    E2eServer refusingServer;
    if (!launchServer(refusingServer, 0, refusing)) {
        return;
    }

    E2eRig rig(L"secrets");
    // A wrong password first, then the right one: the new configuration retries at once.
    rig.begin(sensorsFor(server.port()), kWrongPassword);
    CHECK(rig.waitFor([](const Look& l) { return errorIs(l, "auth"); }, 15s));
    rig.setDriverPassword(kPassword);
    CHECK(rig.waitFor(connectedLook, 15s));
    server.publish(kLuxTopic, "142", true);
    server.publish(kDeskTopic, "occupied", true);
    CHECK(rig.waitFor([](const Look& l) { return presenceIs(l, "present"); }, 10s));
    server.publish(kDeskTopic, "clear", true);
    CHECK(rig.waitFor([](const Look& l) { return presenceIs(l, "absent") && l.dim == Dim::Dimmed; }, 10s));

    rig.startBrowse(serverFor(refusingServer.port()), kPassword);
    std::optional<MqttBrowseSnapshot> browse;
    const Clock::time_point deadline = Clock::now() + 10s;
    while (Clock::now() < deadline) {
        browse = rig.browseNow(1s);
        if (browse && browse->error) {
            break;
        }
        std::this_thread::sleep_for(100ms);
    }
    rig.stopBrowse();
    CHECK(browse.has_value() && browse->error == std::optional<std::string>("subscribe_denied"));
    expectCleanQuit(refusingServer);
    expectCleanQuit(server);

    rig.drainNow();
    CHECK(!rig.diagnostics().empty());
    checkNoSecretsIn(rig.diagnostics());

    // The settings file may hold the address, the user, the topics and the names, but never the password.
    const std::string settings = readText(rig.dir() / L"config.json");
    CHECK(!settings.empty());
    CHECK(settings.find(kPassword) == std::string::npos);
    CHECK(settings.find(kWrongPassword) == std::string::npos);
    const auto holds = [&settings](const char* text) { return settings.find(text) != std::string::npos ? "yes" : "no"; };
    std::printf("mqtt_e2e secrets: %zu diagnostic lines checked; settings file holds the address %s, the user %s, the topics %s, the sensor names %s; the password is absent\n",
                rig.diagnostics().size(), holds(kHost), holds(kUser), holds(kLuxTopic), holds(kLuxName));
}

// Scenario 11: a text on a numeric topic is not a value. The sensor is invalid with no value, and the next number makes it ok.
TEST(mqtt_e2e_unreadable_text_on_a_numeric_topic_is_invalid_until_a_number_arrives)
{
    initApartment();
    E2eServer server;
    if (!launchServer(server, 0, {})) {
        return;
    }
    E2eRig rig(L"unreadable");
    rig.begin(sensorsFor(server.port()), kPassword);
    CHECK(rig.waitFor(connectedLook, 15s));
    CHECK(server.publish(kLuxTopic, "not a number", true));
    CHECK(rig.waitFor([](const Look& l) { return invalidWithoutValue(l, "lux"); }, 15s));
    CHECK(server.publish(kLuxTopic, "142", true));
    CHECK(rig.waitFor(lux142, 15s));
    expectCleanQuit(server);
}

// Scenario 12: a self-signed certificate is refused as untrusted. No CONNECT reaches the server, and the window after the
// refusal shows no plaintext retry: the error stays tls_untrusted and the link stays down.
TEST(mqtt_e2e_self_signed_certificate_is_refused_as_untrusted_without_a_connect)
{
    initApartment();
    SelfSignedCertificate certificate;
    const SelfSignedCertificate::Result made = certificate.make();
    if (made == SelfSignedCertificate::Result::ToolMissing) {
        MISSING_TOOL("mqtt_e2e: openssl is not on PATH and not in Git's usr\\bin, so the TLS check was skipped");
        return;
    }
    CHECK(made == SelfSignedCertificate::Result::Made);
    if (made != SelfSignedCertificate::Result::Made) {
        return;
    }
    E2eServer::Options options;
    options.tlsCert = certificate.cert();
    options.tlsKey = certificate.key();
    E2eServer server;
    if (!launchServer(server, 0, options)) {
        return;
    }
    E2eRig rig(L"tls");
    SensorSettings sensors = sensorsFor(server.port());
    sensors.server.tls = true;
    rig.begin(sensors, kPassword);
    CHECK(rig.waitFor([](const Look& l) { return errorIs(l, "tls_untrusted"); }, 30s));
    CHECK(rig.holdWhile([](const Look& l) { return errorIs(l, "tls_untrusted") && disconnectedLook(l); }, 8s));
    CHECK(server.connectTimes().empty());
    const Look look = rig.look();
    CHECK(disconnectedLook(look));
    CHECK(look.parsed && look.snap.sensors.error == std::optional<std::string>("tls_untrusted"));
    expectCleanQuit(server);
}
