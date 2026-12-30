#pragma once
#include <windows.h>
#include <shellapi.h>

#include <functional>
#include <memory>
#include <optional>
#include <string>

namespace telaviva::host {

class PlatformWindow;

struct TrayStrings {
    std::wstring tooltipDetected;
    std::wstring tooltipAbsent;
    std::wstring tooltipLowLight;
    // Used instead of the three above while presence comes from a sensor, so the tooltip does not speak of a face.
    std::wstring tooltipSensorDetected;
    std::wstring tooltipSensorAbsent;
};

enum class TrayState { Detected, Absent, LowLight };

struct TrayCallbacks {
    std::function<void()> onOpenFlyout;
    // Anchor in screen pixels. fromKeyboard is true when the icon was not under the cursor (Shift+F10 or the menu key).
    std::function<void(POINT anchor, bool fromKeyboard)> onContextMenu;
};

// Notification-area icon (Shell_NotifyIcon V4). Its identity is a fixed GUID,
// so Windows keeps the icon's placement across runs.
class TrayHost {
public:
    TrayHost(PlatformWindow& window, TrayCallbacks callbacks, std::function<TrayStrings()> strings);
    ~TrayHost();

    TrayHost(const TrayHost&) = delete;
    TrayHost& operator=(const TrayHost&) = delete;

    void setState(TrayState state);

    // Chooses the tooltip wording for the presence source: true for a sensor, false for the camera. Refreshes the tooltip
    // only; the icon keeps its state. Set only when the source changes.
    void setPresenceSource(bool fromSensor);

    // Empty RECT when the shell cannot report the icon position.
    RECT iconRect() const;

    void refreshStrings();

private:
    std::optional<LRESULT> onMessage(UINT message, WPARAM wParam, LPARAM lParam);
    NOTIFYICONDATAW identity() const;
    NOTIFYICONDATAW fullData() const;
    const std::wstring& tooltipFor(TrayState state) const;
    HICON loadIconForState() const;
    void addIcon();
    void modifyIcon();
    void replaceIcon();

    PlatformWindow& window_;
    TrayCallbacks callbacks_;
    std::function<TrayStrings()> strings_;
    // Cleared in the destructor; the window handler checks it because the
    // handler stays registered until the window itself is destroyed.
    std::shared_ptr<bool> alive_;
    TrayStrings currentStrings_;
    TrayState state_ = TrayState::Absent;
    // True while presence comes from a sensor; tooltipFor then uses the sensor wording.
    bool fromSensor_ = false;
    HICON icon_ = nullptr;
};

}  // namespace telaviva::host
