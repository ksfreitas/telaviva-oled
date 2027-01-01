// End-to-end Home Assistant checks for Windows (SC-006, SC-007, SC-009, SC-011; plan T061 and T063).
//
// Runs headless: the real Rust core through its C ABI, the real HaDriver with the monotonic interrupt clock and the
// thread-pool timer, the real WebSocket transport, and tools/tests/ha-test-server.mjs on 127.0.0.1. No window is
// created and TelaViva.exe is never started. Every wait is bounded. The token, the entity IDs and the sensor names are
// throwaway values: none is printed, and the core diagnostics of every test are checked for them when it ends.
#include "TestHarness.h"

#include "Platform/CoreBridge.h"
#include "Platform/HaApi.h"
#include "Platform/HaDriver.h"
#include "Platform/JsonCodec.h"
#include "Platform/Scheduler.h"
#include "Platform/SensorSettings.h"
#include "Platform/WebSocketTransport.h"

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
using telaviva::HaBrowseSnapshot;
using telaviva::HaConnection;
using telaviva::HaDriver;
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
constexpr const char* kToken = "tv-e2e-token-5c1d-throwaway";
constexpr const char* kWrongToken = "tv-e2e-wrong-0f3e-throwaway";
// The server's own entities: the test server starts with them, so the suite names them here.
constexpr const char* kLuxEntity = "sensor.office_illuminance";
constexpr const char* kDeskEntity = "binary_sensor.desk_occupancy";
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

// Makes this thread a multithreaded apartment, as ha_transport does.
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
        const std::filesystem::path candidate = dir / L"tools" / L"tests" / L"ha-test-server.mjs";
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

// Collects standard error; the server writes "bad command" there for a stdin line it cannot parse.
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
        // The access token the server accepts.
        std::string token = kToken;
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

    // Changes an entity's state on the server, which sends the change to every subscriber.
    bool setState(const std::string& entityId, const std::string& state)
    {
        return sendLine("{\"cmd\":\"set\",\"entity_id\":" + telaviva::jsonQuote(entityId) +
                        ",\"state\":" + telaviva::jsonQuote(state) + "}");
    }

    // Asks for the server's message report and returns its JSON, or nullopt when none comes in time.
    std::optional<std::string> report(std::chrono::milliseconds timeout)
    {
        if (!io_ || !sendLine(R"({"cmd":"report","reset":false})")) {
            return std::nullopt;
        }
        const std::string prefix = "report ";
        std::unique_lock<std::mutex> lock(io_->mutex);
        std::optional<std::string> found;
        io_->changed.wait_for(lock, timeout, [&] {
            for (auto it = io_->lines.rbegin(); it != io_->lines.rend(); ++it) {
                if (it->text.compare(0, prefix.size(), prefix) == 0) {
                    found = it->text.substr(prefix.size());
                    return true;
                }
            }
            return io_->stdoutEnded;
        });
        return found;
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

    // The arrival time of every "connect" line the server printed: one per WebSocket upgrade it accepted.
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
                               std::to_wstring(fixedPort) + L" --token " + wideOf(options.token);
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

// Starts the test server. A missing node skips the test, as in ha_transport; any other failure fails it.
bool launchServer(E2eServer& server, uint16_t port, const E2eServer::Options& options)
{
    const std::filesystem::path script = findServerScript();
    CHECK(!script.empty());
    if (script.empty()) {
        return false;
    }
    const E2eServer::Start started = server.start(script, port, options);
    if (started == E2eServer::Start::NotInstalled) {
        MISSING_TOOL("ha_e2e: node is not on PATH, so the end-to-end checks were skipped");
        return false;
    }
    CHECK(started == E2eServer::Start::Started);
    return started == E2eServer::Start::Started;
}

// Quit must exit 0, and the server writes "bad command" for any stdin line it cannot parse, so it may not appear.
void expectCleanQuit(E2eServer& server)
{
    const int code = server.quit(5s);
    CHECK_EQ(code, 0);
    const std::string errors = server.errorText();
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

// The last state was not usable: the status is invalid and the sensor holds no value at all.
bool invalidWithoutValue(const Look& look, const char* id)
{
    const SensorValueSnapshot* value = findValue(look, id);
    return value != nullptr && value->status == SensorStatus::Invalid && !value->number && !value->flag;
}

// The state the server reported when the subscription started: the sensor reads false, and the state is not live.
bool initialAbsence(const Look& look, const char* id)
{
    const SensorValueSnapshot* value = findValue(look, id);
    return value != nullptr && value->status == SensorStatus::Ok && value->flag && !*value->flag && !value->live;
}

bool connectionIs(const Look& look, HaConnection connection)
{
    return look.parsed && look.snap.sensors.connection == connection;
}

bool connectedLook(const Look& look) { return connectionIs(look, HaConnection::Connected); }

bool disconnectedLook(const Look& look) { return connectionIs(look, HaConnection::Disconnected); }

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

// The diagnostics must hold none of the address, the token, the entity IDs or the sensor names.
// A failure names the kind of leak, never the value.
void checkNoSecretsIn(const std::vector<std::string>& lines)
{
    struct Secret {
        const char* label;
        const char* value;
    };
    static const Secret secrets[] = {
        {"server address", kHost},          {"token", kToken},
        {"wrong token", kWrongToken},       {"entity ID", kLuxEntity},
        {"entity ID", kDeskEntity},         {"sensor name", kLuxName},
        {"sensor name", kDeskName},
    };
    int leaks = 0;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        for (const Secret& secret : secrets) {
            if (lines[i].find(secret.value) != std::string::npos) {
                std::printf("ha_e2e: diagnostic line %zu holds a %s\n", i + 1, secret.label);
                ++leaks;
            }
        }
    }
    CHECK_EQ(leaks, 0);
}

// ---------------------------------------------------------------------------
// Sensor settings, as the app saves them and hands them to the driver
// ---------------------------------------------------------------------------

// The server as the user types it: http for ws, https for wss. The core adds the WebSocket path.
SensorServerSettings serverFor(uint16_t port, bool tls = false)
{
    SensorServerSettings server;
    server.enabled = true;
    server.url = std::string(tls ? "https://" : "http://") + kHost + ":" + std::to_string(port);
    return server;
}

// A numeric sensor: the entity's state is the number.
SensorItem luxItem()
{
    SensorItem item;
    item.id = "lux";
    item.name = kLuxName;
    item.kind = SensorKind::Numeric;
    item.entityId = kLuxEntity;
    return item;
}

// A boolean sensor: "on" means present, "off" means absent.
SensorItem deskItem()
{
    SensorItem item;
    item.id = "desk";
    item.name = kDeskName;
    item.kind = SensorKind::Boolean;
    item.entityId = kDeskEntity;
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
    // presence protection and the lock. Then the driver is configured with the same server, token and items.
    void begin(const SensorSettings& settings, const std::string& token);

    // The user saved another token: the driver is configured again with it.
    void setDriverToken(const std::string& token)
    {
        token_ = token;
        driver_->configure(sensors_.server, token_, sensors_.items);
    }

    // One read of the core. Forwards the snapshot's sensor tick to the driver, as the app does, and drains the diagnostics.
    Look look();

    // Polls until done holds or the timeout passes. Returns whether it held.
    bool waitFor(const std::function<bool(const Look&)>& done, std::chrono::milliseconds timeout);

    // Polls for the duration. Returns false if keep failed for any read.
    bool holdWhile(const std::function<bool(const Look&)>& keep, std::chrono::milliseconds duration);

    // The browse session takes the normalized address, as the Settings page passes it.
    void startBrowse(const SensorServerSettings& server, const std::string& token)
    {
        const std::optional<std::string> address = telaviva::normalizeHaAddress(server.url);
        CHECK(address.has_value());
        driver_->browseStart(address.value_or(std::string()), token);
    }

    void stopBrowse() { driver_->browseStop(); }

    // The browse list as the driver reports it, or nullopt when no answer comes in time.
    std::optional<HaBrowseSnapshot> browseNow(std::chrono::milliseconds timeout);

    // Polls the browse list until it reports an error or lists entities, or the timeout passes.
    std::optional<HaBrowseSnapshot> browseUntilAnswer(std::chrono::milliseconds timeout)
    {
        const Clock::time_point deadline = Clock::now() + timeout;
        std::optional<HaBrowseSnapshot> browse;
        while (Clock::now() < deadline) {
            browse = browseNow(1s);
            if (browse && (browse->error || !browse->entities.empty())) {
                break;
            }
            std::this_thread::sleep_for(100ms);
        }
        return browse;
    }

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
    std::unique_ptr<telaviva::CoreHaApi> api_;
    std::unique_ptr<telaviva::WebSocketTransport> transport_;
    std::unique_ptr<telaviva::SerialExecutor> executor_;
    std::unique_ptr<HaDriver> driver_;
    SensorSettings sensors_;
    std::string token_;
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
    api_ = std::make_unique<telaviva::CoreHaApi>();
    transport_ = std::make_unique<telaviva::WebSocketTransport>();
    executor_ = std::make_unique<telaviva::SerialExecutor>();
    E2eCore* core = core_.get();
    driver_ = std::make_unique<HaDriver>(*api_, *transport_, *executor_, scheduler_, clock_,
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

void E2eRig::begin(const SensorSettings& settings, const std::string& token)
{
    sensors_ = settings;
    token_ = token;
    submitChecked(R"({"type":"monitor_discovered","monitor":{"id":"m1","name":"m1","identity_status":"stable","connection_path":"usb","brightness":{"supported":true,"value":50,"raw":50,"min":0,"max":100},"volume":{"supported":false,"value":null,"raw":null,"min":0,"max":100}}})");
    submitChecked(R"({"type":"power","on_battery":false})");
    submitChecked(R"({"type":"update_settings","settings":{"presence_protection_enabled":true,"lock_on_absence":true,"lock_delay_s":5.0,"sensors":)" +
                  telaviva::buildSensorSettingsJson(sensors_) + "}}");
    driver_->configure(sensors_.server, token_, sensors_.items);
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

std::optional<HaBrowseSnapshot> E2eRig::browseNow(std::chrono::milliseconds timeout)
{
    // Shared with the callback, which runs on the executor and may outlive this call.
    struct Answer {
        std::mutex mutex;
        std::condition_variable changed;
        std::optional<HaBrowseSnapshot> snapshot;
    };
    auto answer = std::make_shared<Answer>();
    driver_->browseList([answer](const HaBrowseSnapshot& snapshot) {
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
// The server's own message report shows no message with a missing or repeated ID.
TEST(ha_e2e_restart_reconnects_and_the_value_arrives_again)
{
    initApartment();
    E2eServer server;
    if (!launchServer(server, 0, {})) {
        return;
    }
    const uint16_t port = server.port();
    E2eRig rig(L"restart");
    rig.begin(sensorsFor(port), kToken);
    CHECK(rig.waitFor(connectedLook, 15s));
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
    CHECK(server.setState(kLuxEntity, "151"));
    CHECK(rig.waitFor([](const Look& l) { return okNumber(l, "lux", 151.0); }, 60s));
    const double valueSeconds = secondsSince(restarted);
    std::printf("ha_e2e restart: disconnected %.1f s after the stop; connected %.1f s and value 151 %.1f s after the restart\n",
                downSeconds, connectedSeconds, valueSeconds);
    CHECK(connectedSeconds <= 60.0);
    CHECK(valueSeconds <= 60.0);

    const std::optional<std::string> report = server.report(5s);
    CHECK(report.has_value());
    if (report) {
        CHECK(report->find("\"bad_ids\":0") != std::string::npos);
    }
    expectCleanQuit(server);
}

// Scenario 2: a server that stops answering drops the link through the keep-alive, and the link returns after resume.
TEST(ha_e2e_stalled_server_drops_the_link_and_recovers_after_resume)
{
    initApartment();
    E2eServer server;
    if (!launchServer(server, 0, {})) {
        return;
    }
    E2eRig rig(L"stall");
    rig.begin(sensorsFor(server.port()), kToken);
    CHECK(rig.waitFor(connectedLook, 15s));
    CHECK(rig.waitFor(lux142, 15s));

    // The server reads and answers nothing. The keep-alive (30 s of silence) and its pong wait (10 s) drop the link.
    const Clock::time_point stalled = Clock::now();
    CHECK(server.sendLine(R"({"cmd":"stall"})"));
    std::optional<std::string> dropError;
    CHECK(rig.waitFor([&dropError](const Look& l) {
        if (!disconnectedLook(l)) {
            return false;
        }
        dropError = l.snap.sensors.error;
        return true;
    }, 60s));
    const double dropSeconds = secondsSince(stalled);
    // FR-008: the link drops within 40 s of the stall (30 s of silence, then the 10 s pong wait). The 45 s bound
    // leaves a margin, and is the same bound as the macOS stalled-server scenario.
    CHECK(dropSeconds <= 45.0);
    CHECK(dropError == std::optional<std::string>("closed"));

    const Clock::time_point resumed = Clock::now();
    CHECK(server.sendLine(R"({"cmd":"resume"})"));
    CHECK(server.setState(kLuxEntity, "160"));
    CHECK(rig.waitFor(connectedLook, 60s));
    const double connectedSeconds = secondsSince(resumed);
    CHECK(rig.waitFor([](const Look& l) { return okNumber(l, "lux", 160.0); }, 60s));
    const double valueSeconds = secondsSince(resumed);
    std::printf("ha_e2e stall: dropped %.1f s after the stall; connected %.1f s and value 160 %.1f s after resume\n",
                dropSeconds, connectedSeconds, valueSeconds);
    expectCleanQuit(server);
}

// Scenario 3: a wrong token reports "auth" and nothing else; the server accepts no retry, so there is no storm.
TEST(ha_e2e_wrong_token_reports_auth_without_a_retry_storm)
{
    initApartment();
    E2eServer::Options options;
    options.token = kToken;
    E2eServer server;
    if (!launchServer(server, 0, options)) {
        return;
    }
    E2eRig rig(L"auth");
    rig.begin(sensorsFor(server.port()), kWrongToken);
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
    std::printf("ha_e2e auth: %d WebSocket connect in the 10 s after the first\n", attempts);
    CHECK(attempts <= 1);

    const Look look = rig.look();
    CHECK(disconnectedLook(look));
    CHECK(!statusIs(look, "lux", SensorStatus::Ok) && !statusIs(look, "desk", SensorStatus::Ok));
    CHECK(presenceIs(look, "unknown"));
    CHECK(look.dim != Dim::Dimmed);
    CHECK(look.parsed && !look.snap.lock.requested);
    expectCleanQuit(server);
}

// Scenario 4: the browse session with a token the server does not accept reports "auth" and lists nothing.
TEST(ha_e2e_browse_reports_a_refused_token)
{
    initApartment();
    E2eServer server;
    if (!launchServer(server, 0, {})) {
        return;
    }
    E2eRig rig(L"browse");
    rig.begin(disabledSensors(), kToken);
    const Clock::time_point began = Clock::now();
    rig.startBrowse(serverFor(server.port()), kWrongToken);
    const std::optional<HaBrowseSnapshot> browse = rig.browseUntilAnswer(10s);
    rig.stopBrowse();
    CHECK(browse.has_value());
    if (browse) {
        std::printf("ha_e2e browse: refusal reported %.1f s after the start\n", secondsSince(began));
        CHECK(browse->error == std::optional<std::string>("auth"));
        CHECK(browse->entities.empty());
    }
    expectCleanQuit(server);
}

// Scenario 5: the browse session lists the server's entities, with their kinds.
TEST(ha_e2e_browse_lists_the_entities_of_the_server)
{
    initApartment();
    E2eServer server;
    if (!launchServer(server, 0, {})) {
        return;
    }
    E2eRig rig(L"list");
    rig.begin(disabledSensors(), kToken);
    rig.startBrowse(serverFor(server.port()), kToken);
    const std::optional<HaBrowseSnapshot> browse = rig.browseUntilAnswer(10s);
    rig.stopBrowse();
    CHECK(browse.has_value());
    if (browse) {
        CHECK(!browse->error);
        const auto find = [&browse](const char* entityId) -> const telaviva::HaBrowseEntity* {
            for (const telaviva::HaBrowseEntity& entity : browse->entities) {
                if (entity.entityId == entityId) {
                    return &entity;
                }
            }
            return nullptr;
        };
        const telaviva::HaBrowseEntity* lux = find(kLuxEntity);
        const telaviva::HaBrowseEntity* desk = find(kDeskEntity);
        CHECK(lux != nullptr && lux->kind == SensorKind::Numeric);
        CHECK(desk != nullptr && desk->kind == SensorKind::Boolean);
    }
    expectCleanQuit(server);
}

// Scenario 6: the desk sensor's state says unavailable. The sensor is offline and presence is unknown: no dim, no lock.
TEST(ha_e2e_unavailable_state_never_dims_or_locks)
{
    initApartment();
    E2eServer server;
    if (!launchServer(server, 0, {})) {
        return;
    }
    E2eRig rig(L"offline");
    rig.begin(sensorsFor(server.port()), kToken);
    CHECK(rig.waitFor(connectedLook, 15s));
    CHECK(server.setState(kDeskEntity, "on"));
    CHECK(rig.waitFor([](const Look& l) { return presenceIs(l, "present"); }, 10s));

    CHECK(server.setState(kDeskEntity, "unavailable"));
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

// Scenario 7: the state read when the subscription starts is not live. Presence waits for a change; a present and then
// an absent change both count.
TEST(ha_e2e_initial_absence_is_not_live_until_a_change_arrives)
{
    initApartment();
    E2eServer server;
    if (!launchServer(server, 0, {})) {
        return;
    }
    E2eRig rig(L"initial");
    rig.begin(sensorsFor(server.port()), kToken);
    CHECK(rig.waitFor(connectedLook, 15s));
    CHECK(rig.waitFor([](const Look& l) { return initialAbsence(l, "desk"); }, 10s));
    CHECK(rig.holdWhile([](const Look& l) { return presenceIs(l, "unknown") && dimNormal(l) && lockIdle(l); }, 2s));

    CHECK(server.setState(kDeskEntity, "on"));
    CHECK(rig.waitFor([](const Look& l) { return presenceIs(l, "present") && dimNormal(l); }, 5s));
    CHECK(server.setState(kDeskEntity, "off"));
    CHECK(rig.waitFor([](const Look& l) { return presenceIs(l, "absent") && l.dim == Dim::Dimmed; }, 8s));
    // Positive control for scenarios 6 and 9: the same confirmed absence requests a lock after the 5 s delay,
    // so their "no lock" checks can fail when a lock would be requested.
    CHECK(rig.waitFor([](const Look& l) { return l.parsed && l.snap.lock.requested; }, 12s));
    expectCleanQuit(server);
}

// Scenario 8: 2000 states in a burst. The core neither crashes nor loses the last one.
TEST(ha_e2e_chatty_server_last_state_wins)
{
    initApartment();
    E2eServer server;
    if (!launchServer(server, 0, {})) {
        return;
    }
    E2eRig rig(L"chatty");
    rig.begin(sensorsFor(server.port()), kToken);
    CHECK(rig.waitFor(connectedLook, 15s));

    const Clock::time_point burst = Clock::now();
    bool allSent = true;
    for (int i = 0; i < 2000; ++i) {
        allSent = server.setState(kLuxEntity, std::to_string(i)) && allSent;
    }
    CHECK(allSent);
    CHECK(rig.waitFor([](const Look& l) { return okNumber(l, "lux", 1999.0); }, 30s));
    std::printf("ha_e2e chatty: 2000 states sent; the last one (1999) reached the core %.2f s after the burst\n",
                secondsSince(burst));
    CHECK(connectedLook(rig.look()));
    expectCleanQuit(server);
}

// Scenario 9: the server stops while a monitor follows the lux sensor and presence comes from the desk sensor.
// Nothing dims, and no lock is requested, through the lock delay.
TEST(ha_e2e_stopping_the_server_while_following_and_present_never_dims_or_locks)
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
    rig.begin(sensors, kToken);
    CHECK(rig.waitFor(connectedLook, 15s));
    CHECK(server.setState(kLuxEntity, "500"));
    CHECK(server.setState(kDeskEntity, "on"));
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

// Scenario 10: each server run ends with quit and exit code 0.
TEST(ha_e2e_each_server_run_exits_zero_after_quit)
{
    initApartment();
    E2eServer server;
    if (!launchServer(server, 0, {})) {
        return;
    }
    E2eRig rig(L"quit");
    rig.begin(sensorsFor(server.port()), kToken);
    CHECK(rig.waitFor(connectedLook, 15s));
    CHECK(server.setState(kLuxEntity, "142"));
    CHECK(rig.waitFor(lux142, 15s));
    CHECK(!server.connectTimes().empty());
    expectCleanQuit(server);
}

// Scenario 11: the diagnostics and the settings file hold no token, and the diagnostics hold no address, entity ID or name.
TEST(ha_e2e_diagnostics_and_settings_hold_no_secrets)
{
    initApartment();
    E2eServer server;
    if (!launchServer(server, 0, {})) {
        return;
    }
    E2eRig rig(L"secrets");
    // A wrong token first, then the right one: the new configuration retries at once.
    rig.begin(sensorsFor(server.port()), kWrongToken);
    CHECK(rig.waitFor([](const Look& l) { return errorIs(l, "auth"); }, 15s));
    rig.setDriverToken(kToken);
    CHECK(rig.waitFor(connectedLook, 15s));
    CHECK(server.setState(kLuxEntity, "142"));
    CHECK(server.setState(kDeskEntity, "on"));
    CHECK(rig.waitFor([](const Look& l) { return presenceIs(l, "present"); }, 10s));
    CHECK(server.setState(kDeskEntity, "off"));
    CHECK(rig.waitFor([](const Look& l) { return presenceIs(l, "absent") && l.dim == Dim::Dimmed; }, 10s));

    rig.startBrowse(serverFor(server.port()), kWrongToken);
    const std::optional<HaBrowseSnapshot> browse = rig.browseUntilAnswer(10s);
    rig.stopBrowse();
    CHECK(browse.has_value() && browse->error == std::optional<std::string>("auth"));
    expectCleanQuit(server);

    rig.drainNow();
    CHECK(!rig.diagnostics().empty());
    checkNoSecretsIn(rig.diagnostics());

    // The settings file may hold the address, the entity IDs and the names, but never the token.
    const std::string settings = readText(rig.dir() / L"config.json");
    CHECK(!settings.empty());
    CHECK(settings.find(kToken) == std::string::npos);
    CHECK(settings.find(kWrongToken) == std::string::npos);
    const auto holds = [&settings](const char* text) { return settings.find(text) != std::string::npos ? "yes" : "no"; };
    std::printf("ha_e2e secrets: %zu diagnostic lines checked; settings file holds the address %s, the entity IDs %s, the sensor names %s; the token is absent\n",
                rig.diagnostics().size(), holds(kHost), holds(kLuxEntity), holds(kLuxName));
}

// Scenario 12: a text on a numeric entity is not a value. The sensor is invalid with no value, and the next number makes it ok.
TEST(ha_e2e_unreadable_text_on_a_numeric_entity_is_invalid_until_a_number_arrives)
{
    initApartment();
    E2eServer server;
    if (!launchServer(server, 0, {})) {
        return;
    }
    E2eRig rig(L"unreadable");
    rig.begin(sensorsFor(server.port()), kToken);
    CHECK(rig.waitFor(connectedLook, 15s));
    CHECK(server.setState(kLuxEntity, "not a number"));
    CHECK(rig.waitFor([](const Look& l) { return invalidWithoutValue(l, "lux"); }, 15s));
    CHECK(server.setState(kLuxEntity, "142"));
    CHECK(rig.waitFor(lux142, 15s));
    expectCleanQuit(server);
}

// Scenario 13: a self-signed certificate is refused as untrusted. No WebSocket upgrade reaches the server, and the
// window after the refusal shows no retry that gets through: the error stays tls_untrusted and the link stays down.
TEST(ha_e2e_self_signed_certificate_is_refused_as_untrusted_without_a_connect)
{
    initApartment();
    SelfSignedCertificate certificate;
    const SelfSignedCertificate::Result made = certificate.make();
    if (made == SelfSignedCertificate::Result::ToolMissing) {
        MISSING_TOOL("ha_e2e: openssl is not on PATH and not in Git's usr\\bin, so the TLS check was skipped");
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
    sensors.server = serverFor(server.port(), true);
    rig.begin(sensors, kToken);
    CHECK(rig.waitFor([](const Look& l) { return errorIs(l, "tls_untrusted"); }, 30s));
    CHECK(rig.holdWhile([](const Look& l) { return errorIs(l, "tls_untrusted") && disconnectedLook(l); }, 8s));
    CHECK(server.connectTimes().empty());
    const Look look = rig.look();
    CHECK(disconnectedLook(look));
    CHECK(look.parsed && look.snap.sensors.error == std::optional<std::string>("tls_untrusted"));
    expectCleanQuit(server);
}
