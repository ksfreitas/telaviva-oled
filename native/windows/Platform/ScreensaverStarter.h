#pragma once
// Starts the Windows screensaver for the absence action and reports whether it runs.
// A configured screensaver is started with SC_SCREENSAVE; without one, the blank
// scrnsave.scr shipped with Windows is launched and its process is watched.
// This header does not depend on windows.h: the Win32 calls live in ScreensaverStarter.cpp.
#include "ScreensaverMonitor.h"

#include <functional>
#include <mutex>
#include <optional>
#include <string>

namespace telaviva {

// The screensaver settings from HKCU\Control Panel\Desktop, read without writing.
struct ScreensaverConfig {
    bool active = false;
    std::wstring path;
};

struct IScreensaverConfigReader {
    virtual ~IScreensaverConfigReader() = default;
    virtual ScreensaverConfig read() = 0;
};

enum class SaverStart { Requested, Unavailable };

struct IScreensaverStarter {
    virtual ~IScreensaverStarter() = default;
    // Requested when the screensaver was asked to start; Unavailable when nothing was started.
    virtual SaverStart start() = 0;
};

// The command line that launches the blank screensaver: the quoted path, then " /s".
std::wstring blankSaverCommandLine(const std::wstring& scrPath);

// Thin seam over the Win32 calls so the starter and the probe are testable.
struct IScreensaverOs {
    virtual ~IScreensaverOs() = default;
    virtual bool postScreensaveCommand() = 0;                   // WM_SYSCOMMAND / SC_SCREENSAVE
    virtual bool fileExists(const std::wstring& path) = 0;      // true for a file, not a directory
    virtual std::wstring systemDirectory() = 0;                 // e.g. C:\Windows\System32
    virtual bool launchBlank(const std::wstring& scrPath) = 0;  // starts "<scrPath> /s" and keeps its process
    virtual bool ownedProcessAlive() = 0;                       // true while the launchBlank process runs
};

// Starts the configured screensaver when one is set, else the blank scrnsave.scr.
class ScreensaverStarter final : public IScreensaverStarter {
public:
    ScreensaverStarter(IScreensaverConfigReader& reader, IScreensaverOs& os);

    SaverStart start() override;

private:
    IScreensaverConfigReader& reader_;
    IScreensaverOs& os_;
};

// Reports running when SPI_GETSCREENSAVERRUNNING says so, or when the blank screensaver
// process this app started is still alive. nullopt only when the SPI query fails and no
// owned process runs.
class CompositeScreensaverProbe final : public IScreensaverProbe {
public:
    CompositeScreensaverProbe(IScreensaverProbe& spi, IScreensaverOs& os);

    std::optional<bool> isRunning() override;

private:
    IScreensaverProbe& spi_;
    IScreensaverOs& os_;
};

// Reads SCRNSAVE.EXE and ScreenSaveActive with RegGetValueW. Missing values give an
// inactive setting and an empty path.
class RegistryScreensaverConfigReader final : public IScreensaverConfigReader {
public:
    ScreensaverConfig read() override;
};

class Win32ScreensaverOs final : public IScreensaverOs {
public:
    // messageWindow is the app's hidden HWND passed as void* (nullptr falls back to GetDesktopWindow()).
    // onOwnedProcessExit runs on a thread-pool thread when the blank screensaver process ends.
    Win32ScreensaverOs(void* messageWindow, std::function<void()> onOwnedProcessExit);
    // Unregisters the exit wait (blocking until a running callback returns) and closes the process handle.
    ~Win32ScreensaverOs();

    Win32ScreensaverOs(const Win32ScreensaverOs&) = delete;
    Win32ScreensaverOs& operator=(const Win32ScreensaverOs&) = delete;

    bool postScreensaveCommand() override;
    bool fileExists(const std::wstring& path) override;
    std::wstring systemDirectory() override;
    bool launchBlank(const std::wstring& scrPath) override;
    bool ownedProcessAlive() override;

private:
    // Stops watching and closes the owned process. Must not be called while holding processMutex_.
    void releaseOwnedProcess();

    void* messageWindow_ = nullptr;
    std::function<void()> onOwnedProcessExit_;
    // Guards process_ and wait_, which the probe reads from another thread.
    std::mutex processMutex_;
    void* process_ = nullptr;  // HANDLE of the blank screensaver process, owned by this object
    void* wait_ = nullptr;     // HANDLE of the registered exit wait
};

}  // namespace telaviva
