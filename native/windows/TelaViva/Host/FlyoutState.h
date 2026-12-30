#pragma once

#include <string>
#include <vector>

namespace telaviva::host {

enum class PresenceIcon { Detected, Absent, LowLight, Off };

struct SliderState {
    bool available = false;
    double value = 0;  // 0..100, what the slider shows (draft or observed)
    std::wstring reason;  // localized text when unavailable, empty otherwise
    // The last apply was rejected; value then holds the confirmed or observed value.
    bool failed = false;
};

struct MonitorCardState {
    std::string id;
    std::wstring name;
    std::wstring status;  // localized short status
    // Line under the name: the follow caption, or the status when it is not ready; empty otherwise.
    std::wstring subtitle;
    bool controllable = false;
    // The ambient sensor drives this monitor: follow is on, the Laptop is available and the curve is complete.
    bool followed = false;
    SliderState brightness;
    SliderState volume;
    // Protection controls. Visibility comes from ProtectionRules; the value is the stored
    // target (clamped to 1..50 by the card, which saves the clamped value).
    bool protectionToggleVisible = false;
    bool protectionOn = true;
    bool protectionRowVisible = false;
    double protectionValue = 0;
    // False when the monitor has no DDC brightness; the slider is then disabled and the value never saved.
    bool protectionBrightnessSupported = false;
    // The built-in (Laptop) screen card. Its brightness goes through setBuiltinBrightness, and it has no volume.
    bool isBuiltin = false;
    bool hideVolume = false;
    // Localized note under the brightness row, empty when there is none.
    std::wstring notice;
};

// Warning at the top of the flyout while the camera needs attention.
struct CameraNotice {
    bool visible = false;
    // Permission denial links to the Windows privacy setting.
    bool permission = false;
    std::wstring text;
};

struct FlyoutState {
    std::vector<MonitorCardState> monitors;
    PresenceIcon presence = PresenceIcon::Off;
    // True when presence.source is not camera, so the tray tooltip speaks of presence rather than a face.
    bool presenceFromSensor = false;
    // Header line under the app title: "Camera: <status>", or the presence line when a sensor is the presence source.
    std::wstring cameraText;
    CameraNotice cameraNotice;
    // Low light: the flyout shows its banner; cameraNotice keeps its own rule.
    bool cameraLowLight = false;
    // The problem line that a camera and sensor source shows under the header line; empty when there is none.
    std::wstring presenceProblem;
    // The header dot uses the attention colour: the presence sensor reports a problem that needs attention.
    bool presenceAttention = false;
    // False when the core is not open; the flyout then shows a notice instead of monitors.
    bool coreAvailable = true;
};

struct IFlyoutActions {
    virtual ~IFlyoutActions() = default;
    virtual void setBrightness(const std::string& monitorId, double value) = 0;
    virtual void setVolume(const std::string& monitorId, double value) = 0;
    virtual void setMonitorProtected(const std::string& monitorId, bool protectedOn) = 0;
    virtual void setProtectionBrightness(const std::string& monitorId, double value) = 0;
    // Writes the Laptop screen level directly to the panel, not through the core.
    virtual void setBuiltinBrightness(double value) = 0;
    virtual void refresh() = 0;
    virtual void openSettings() = 0;
    virtual void quit() = 0;
};

}  // namespace telaviva::host
