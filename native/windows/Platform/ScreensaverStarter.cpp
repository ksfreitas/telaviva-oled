#include "ScreensaverStarter.h"

#include <windows.h>

#include <utility>

#pragma comment(lib, "user32.lib")
#pragma comment(lib, "advapi32.lib")

namespace telaviva {

namespace {

// Desktop settings key, under HKEY_CURRENT_USER.
constexpr wchar_t kDesktopKey[] = L"Control Panel\\Desktop";

// Reads a REG_SZ or REG_EXPAND_SZ value into out. Returns false, and leaves out unchanged,
// when the value is missing or has another type. Read-only: the registry is never written.
bool readStringValue(const wchar_t* name, std::wstring& out)
{
    const DWORD types = RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ;
    // The first call sizes the buffer. RegGetValueW expands REG_EXPAND_SZ values itself.
    DWORD bytes = 0;
    if (RegGetValueW(HKEY_CURRENT_USER, kDesktopKey, name, types, nullptr, nullptr, &bytes) != ERROR_SUCCESS) {
        return false;
    }
    // One extra character keeps room for a terminator if the stored value has none.
    std::wstring buffer(bytes / sizeof(wchar_t) + 1, L'\0');
    DWORD size = static_cast<DWORD>(buffer.size() * sizeof(wchar_t));
    if (RegGetValueW(HKEY_CURRENT_USER, kDesktopKey, name, types, nullptr, buffer.data(), &size) != ERROR_SUCCESS) {
        return false;
    }
    out = buffer.c_str();
    return true;
}

// True when a name already carries its location: a path separator or a drive colon.
bool hasLocation(const std::wstring& path)
{
    return path.find_first_of(L"\\/:") != std::wstring::npos;
}

// Runs on a thread-pool thread when the owned process ends. The context is the callback
// stored in the Win32ScreensaverOs, which outlives the registered wait.
VOID CALLBACK onOwnedProcessExited(PVOID context, BOOLEAN)
{
    auto* onExit = static_cast<std::function<void()>*>(context);
    if (*onExit) {
        (*onExit)();
    }
}

}  // namespace

ScreensaverStarter::ScreensaverStarter(IScreensaverConfigReader& reader, IScreensaverOs& os)
    : reader_(reader), os_(os)
{
}

SaverStart ScreensaverStarter::start()
{
    const ScreensaverConfig config = reader_.read();
    if (config.active && !config.path.empty()) {
        // A bare file name, as SCRNSAVE.EXE often stores it, lives in the system directory.
        const std::wstring resolved =
            hasLocation(config.path) ? config.path : os_.systemDirectory() + L"\\" + config.path;
        if (os_.fileExists(resolved)) {
            // SC_SCREENSAVE runs the configured screensaver with its own security settings.
            return os_.postScreensaveCommand() ? SaverStart::Requested : SaverStart::Unavailable;
        }
    }

    // No usable configured screensaver: fall back to the blank scrnsave.scr shipped with Windows.
    const std::wstring blank = os_.systemDirectory() + L"\\scrnsave.scr";
    if (!os_.fileExists(blank)) {
        return SaverStart::Unavailable;
    }
    return os_.launchBlank(blank) ? SaverStart::Requested : SaverStart::Unavailable;
}

CompositeScreensaverProbe::CompositeScreensaverProbe(IScreensaverProbe& spi, IScreensaverOs& os)
    : spi_(spi), os_(os)
{
}

std::optional<bool> CompositeScreensaverProbe::isRunning()
{
    const std::optional<bool> spiRunning = spi_.isRunning();
    if (spiRunning.has_value() && *spiRunning) {
        return true;
    }
    // SPI_GETSCREENSAVERRUNNING may stay false for a blank screensaver this app launched
    // directly, so the owned process counts as running too.
    if (os_.ownedProcessAlive()) {
        return true;
    }
    // SPI failed and nothing is owned: the state is unknown. Otherwise it is not running.
    if (!spiRunning.has_value()) {
        return std::nullopt;
    }
    return false;
}

ScreensaverConfig RegistryScreensaverConfigReader::read()
{
    ScreensaverConfig config;
    std::wstring activeValue;
    if (readStringValue(L"ScreenSaveActive", activeValue)) {
        config.active = activeValue == L"1";
    }
    readStringValue(L"SCRNSAVE.EXE", config.path);
    return config;
}

Win32ScreensaverOs::Win32ScreensaverOs(void* messageWindow, std::function<void()> onOwnedProcessExit)
    : messageWindow_(messageWindow), onOwnedProcessExit_(std::move(onOwnedProcessExit))
{
}

Win32ScreensaverOs::~Win32ScreensaverOs()
{
    releaseOwnedProcess();
}

bool Win32ScreensaverOs::postScreensaveCommand()
{
    // The window that receives SC_SCREENSAVE is the app's hidden window, whose handler must pass
    // WM_SYSCOMMAND on to DefWindowProc. A nullptr messageWindow falls back to GetDesktopWindow().
    // The owner confirms on hardware which window works, see specs/archived/screensaver-on-absence/validation.md.
    HWND target = static_cast<HWND>(messageWindow_);
    if (target == nullptr) {
        target = GetDesktopWindow();
    }
    return PostMessageW(target, WM_SYSCOMMAND, SC_SCREENSAVE, 0) != FALSE;
}

bool Win32ScreensaverOs::fileExists(const std::wstring& path)
{
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring Win32ScreensaverOs::systemDirectory()
{
    std::wstring directory(MAX_PATH, L'\0');
    UINT length = GetSystemDirectoryW(directory.data(), static_cast<UINT>(directory.size()));
    if (length >= directory.size()) {
        // The buffer was too small: length is the size needed, terminator included.
        directory.resize(length);
        length = GetSystemDirectoryW(directory.data(), static_cast<UINT>(directory.size()));
    }
    if (length == 0 || length >= directory.size()) {
        return std::wstring();
    }
    directory.resize(length);
    return directory;
}

std::wstring blankSaverCommandLine(const std::wstring& scrPath)
{
    return L"\"" + scrPath + L"\" /s";
}

bool Win32ScreensaverOs::launchBlank(const std::wstring& scrPath)
{
    // A previously launched process is no longer watched or kept once a new one starts.
    releaseOwnedProcess();

    // CreateProcessW may write into the command line buffer, so it gets a writable copy.
    std::wstring commandLine = blankSaverCommandLine(scrPath);
    STARTUPINFOW startup{};
    startup.cb = static_cast<DWORD>(sizeof(startup));
    PROCESS_INFORMATION info{};
    if (CreateProcessW(nullptr, commandLine.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &startup, &info) == FALSE) {
        return false;
    }
    // Only the process handle is kept, so the thread handle is closed at once.
    CloseHandle(info.hThread);

    // A failed registration is not fatal: the process still runs, ownedProcessAlive still
    // reports it, and the monitor's poll still sees it end.
    HANDLE wait = nullptr;
    const BOOL registered = RegisterWaitForSingleObject(&wait, info.hProcess, onOwnedProcessExited,
                                                        &onOwnedProcessExit_, INFINITE, WT_EXECUTEONLYONCE);

    std::lock_guard<std::mutex> lock(processMutex_);
    process_ = info.hProcess;
    wait_ = (registered != FALSE) ? wait : nullptr;
    return true;
}

bool Win32ScreensaverOs::ownedProcessAlive()
{
    std::lock_guard<std::mutex> lock(processMutex_);
    if (process_ == nullptr) {
        return false;
    }
    // A zero-timeout wait reports whether the process is still running, without blocking.
    return WaitForSingleObject(process_, 0) == WAIT_TIMEOUT;
}

void Win32ScreensaverOs::releaseOwnedProcess()
{
    HANDLE wait = nullptr;
    HANDLE process = nullptr;
    {
        std::lock_guard<std::mutex> lock(processMutex_);
        wait = wait_;
        process = process_;
        wait_ = nullptr;
        process_ = nullptr;
    }
    // Outside the lock: a callback still running may call ownedProcessAlive, which takes it,
    // and UnregisterWaitEx waits for that callback to return.
    if (wait != nullptr) {
        UnregisterWaitEx(wait, INVALID_HANDLE_VALUE);
    }
    if (process != nullptr) {
        CloseHandle(process);
    }
}

}  // namespace telaviva
