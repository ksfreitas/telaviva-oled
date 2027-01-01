#include "pch.h"

#include "Host/AppController.h"
#include "Host/Dxva2PortProvider.h"
#include "Host/OsdController.h"
#include "Host/PlatformWindow.h"
#include "Host/SensorService.h"
#include "Host/Strings.h"
#include "Host/ThreadExecutor.h"

#include "Platform/AdapterCatalog.h"
#include "Platform/AdaptiveBrightness.h"
#include "Platform/AmbientCalibrationController.h"
#include "Platform/AppPaths.h"
#include "Platform/AudioOwner.h"
#include "Platform/AutoUpdateScheduler.h"
#include "Platform/BrightnessRecoveryController.h"
#include "Platform/BuiltInProtection.h"
#include "Platform/CalibrationSession.h"
#include "Platform/CameraLifecycleDriver.h"
#include "Platform/CameraSelection.h"
#include "Platform/CameraStatusText.h"
#include "Platform/ControlsApi.h"
#include "Platform/ControlsDriver.h"
#include "Platform/ControlsTypes.h"
#include "Platform/CoreBridge.h"
#include "Platform/CoreLifecycleApi.h"
#include "Platform/DdcController.h"
#include "Platform/Diagnostics.h"
#include "Platform/DeviceSelection.h"
#include "Platform/DisplayCatalog.h"
#include "Platform/EfficiencyController.h"
#include "Platform/InferenceFailureStore.h"
#include "Platform/InferenceHost.h"
#include "Platform/JsonCodec.h"
#include "Platform/KeepAwakeController.h"
#include "Platform/KeyHook.h"
#include "Platform/KeyRoute.h"
#include "Platform/LaptopDetection.h"
#include "Platform/LaptopPanel.h"
#include "Platform/LaunchAtLogin.h"
#include "Platform/LockCoordinator.h"
#include "Platform/MediaCaptureBackend.h"
#include "Platform/MonitorHandles.h"
#include "Platform/OsdModel.h"
#include "Platform/OsdPolicy.h"
#include "Platform/PowerEvents.h"
#include "Platform/ProtectionRules.h"
#include "Platform/Scheduler.h"
#include "Platform/ScreensaverMonitor.h"
#include "Platform/SensorStatusText.h"
#include "Platform/ScreensaverStarter.h"
#include "Platform/SelftestFrame.h"
#include "Platform/SessionEvents.h"
#include "Platform/SessionLocker.h"
#include "Platform/SettingsModel.h"
#include "Platform/SystemClock.h"
#include "Platform/SystemSleeper.h"
#include "Platform/UpdateChecker.h"
#include "Platform/UpdatePreferences.h"
#include "Platform/Win32Efficiency.h"
#include "Platform/Win32KeepAwakeBackend.h"
#include "Platform/WinHttpGet.h"

#include <winrt/Windows.System.Threading.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>

using namespace std::chrono_literals;

namespace telaviva::host {

namespace {

// Posted to the window when the Laptop becomes unavailable from a thread other than the UI thread
// (the snapshot thread, or the lid callback). The handler ends an active calibration on the UI thread.
constexpr UINT kLaptopUnavailableMessage = WM_APP + 0x31;

// Trailing delay for the protection brightness slider: one settings submission per pause in dragging.
constexpr std::chrono::milliseconds kProtectionDelay{150};

// Timer units as DispatcherQueueTimer and TimeSpan count them: 100 ns ticks.
constexpr std::int64_t kTicksPerMillisecond = 10'000;

// The face model file name in models\ next to the executable. It must match the file that
// packaging/windows/build-app.ps1 packages; the macOS app names the same file in PresenceCamera.swift.
constexpr wchar_t kFaceModelFile[] = L"face_detection_retinaface_mb025.onnx";

std::wstring toWide(std::string_view text)
{
    if (text.empty()) {
        return {};
    }
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return out;
}

std::string toUtf8(std::wstring_view text)
{
    if (text.empty()) {
        return {};
    }
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0,
        nullptr, nullptr);
    if (size <= 0) {
        return {};
    }
    std::string out(static_cast<std::size_t>(size), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size, nullptr,
        nullptr);
    return out;
}

// BCP 47 name of the user's locale, for the core's compatibility field.
std::string userLocaleName()
{
    wchar_t name[LOCALE_NAME_MAX_LENGTH]{};
    if (GetUserDefaultLocaleName(name, LOCALE_NAME_MAX_LENGTH) == 0) {
        return {};
    }
    return toUtf8(std::wstring_view{ name });
}

// TELAVIVA_LOG_LEVEL lowercased, for the diagnostics level. Empty when unset, too long or not ASCII.
std::string requestedLogLevel()
{
    wchar_t value[32]{};
    const DWORD length = GetEnvironmentVariableW(L"TELAVIVA_LOG_LEVEL", value, 32);
    if (length == 0 || length >= 32) {
        return {};
    }
    std::string text;
    for (DWORD index = 0; index < length; ++index) {
        const wchar_t c = value[index];
        if (c > 127) {
            return {};
        }
        const char lower = (c >= L'A' && c <= L'Z') ? static_cast<char>(c - L'A' + 'a') : static_cast<char>(c);
        text.push_back(lower);
    }
    return text;
}

// Short form of a monitor id for traces: its last eight characters.
std::string traceMonitor(const std::string& monitorId)
{
    return monitorId.size() > 8 ? monitorId.substr(monitorId.size() - 8) : monitorId;
}

// Full path of this executable, which the launch-at-login command starts.
std::wstring executablePath()
{
    // GetModuleFileNameW truncates silently when the buffer is too small, so the buffer grows
    // until the path fits.
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0) {
            return {};
        }
        if (length < path.size()) {
            path.resize(length);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

// Hands commands to the core on behalf of DdcController.
class BridgeSubmitter final : public ICoreSubmitter {
public:
    explicit BridgeSubmitter(CoreBridge& bridge) : bridge_(bridge) {}

    int submit(const std::string& json) override { return bridge_.submit(json); }

private:
    CoreBridge& bridge_;
};

// A channel with a hardware error reports a status outside this list. Only supported
// channels are checked, since an unsupported channel has no hardware to fail.
bool channelFailed(const ChannelSnapshot& channel)
{
    if (!channel.supported) {
        return false;
    }
    const std::string& status = channel.status;
    return !(status == "ready" || status == "pending" || status == "verifying_ownership" ||
        status == "read_required");
}

// The snapshot value as a 0..100 percent. The core's normalized value is used when present; otherwise it is
// computed from observed, or from raw when the core sent no observed value.
double observedPercent(const ChannelSnapshot& channel)
{
    if (channel.normalized) {
        if (!std::isfinite(*channel.normalized)) {
            return 0.0;
        }
        return std::clamp(*channel.normalized, 0.0, 100.0);
    }
    double value = 0.0;
    if (channel.observed) {
        value = *channel.observed;
    } else if (channel.raw && channel.max > channel.min) {
        value = (*channel.raw - channel.min) / (channel.max - channel.min) * 100.0;
    }
    if (!std::isfinite(value)) {
        return 0.0;
    }
    return std::clamp(value, 0.0, 100.0);
}

// One monitor's curve as the calibration controller reads it. Points keep the order the core sent.
AmbientCurve curveFor(const SettingsSnapshot& settings, const std::string& monitorId)
{
    AmbientCurve curve;
    const auto found = settings.ambientCurves.find(monitorId);
    if (found != settings.ambientCurves.end()) {
        for (const AmbientCurvePointSnapshot& point : found->second) {
            curve.points.push_back(AmbientCurvePoint{ point.monitor, point.builtin });
        }
    }
    return curve;
}

AmbientCurveMap curveMapFrom(const SettingsSnapshot& settings)
{
    AmbientCurveMap curves;
    for (const auto& entry : settings.ambientCurves) {
        curves[entry.first] = curveFor(settings, entry.first);
    }
    return curves;
}

std::optional<std::string> noticeKey(const std::optional<CalibrationNotice>& notice)
{
    if (!notice) {
        return std::nullopt;
    }
    switch (*notice) {
    case CalibrationNotice::BuiltInUnreadable: return std::string{ "builtInUnreadable" };
    case CalibrationNotice::BuiltInWriteFailed: return std::string{ "builtInWriteFailed" };
    case CalibrationNotice::BuiltInUnavailable: return std::string{ "builtInUnavailable" };
    case CalibrationNotice::AutoBrightnessUnknown: return std::string{ "autoBrightnessUnknown" };
    case CalibrationNotice::AutoBrightnessNotChanged: return std::string{ "autoBrightnessNotChanged" };
    case CalibrationNotice::RecoveryFailed: return std::string{ "recoveryFailed" };
    case CalibrationNotice::ProtectionActive: return std::string{ "protectionActive" };
    case CalibrationNotice::MonitorRecoveryGaveUp: return std::string{ "monitorRecoveryGaveUp" };
    }
    return std::nullopt;
}

// The calibration seams. The controller runs on the UI thread; the snapshot copies are written on
// the snapshot thread, so the reads take the mutex that guards them.
class PanelAdapter final : public ICalibrationPanel {
public:
    explicit PanelAdapter(WmiPanel& panel) : panel_(panel) {}

    std::optional<double> panelPercent() override { return panel_.readPercent(); }
    bool setPanelPercent(double percent) override { return panel_.setPercent(percent); }

private:
    WmiPanel& panel_;
};

class FollowPauseAdapter final : public IFollowPause {
public:
    explicit FollowPauseAdapter(LaptopPanelFollower& follower) : follower_(follower) {}

    void setCalibrating(bool calibrating) override { follower_.onCalibrationChanged(calibrating); }
    bool paused() override { return !follower_.canCalibrate(); }

private:
    LaptopPanelFollower& follower_;
};

class MonitorsAdapter final : public ICalibrationMonitors {
public:
    MonitorsAdapter(std::mutex& mutex, const Snapshot& latest, telaviva::ControlsDriver& controls)
        : mutex_(mutex), latest_(latest), controls_(controls) {}

    std::optional<double> observedPercent(const std::string& monitorId) override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        for (const MonitorSnapshot& monitor : latest_.monitors) {
            if (monitor.id == monitorId) {
                const ChannelSnapshot& channel = monitor.brightness;
                if (!channel.observed && !channel.raw) {
                    return std::nullopt;
                }
                return ::telaviva::host::observedPercent(channel);
            }
        }
        return std::nullopt;
    }

    bool setPercent(const std::string& monitorId, double percent) override
    {
        return controls_.slider(monitorId, "brightness", percent).has_value();
    }

private:
    std::mutex& mutex_;
    const Snapshot& latest_;
    telaviva::ControlsDriver& controls_;
};

class SettingsAdapter final : public ICalibrationSettings {
public:
    SettingsAdapter(std::mutex& mutex, const SettingsSnapshot& latest, CoreBridge& bridge)
        : mutex_(mutex), latest_(latest), bridge_(bridge) {}

    SettingsDraft currentDraft() override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return draftFromSnapshotSettings(latest_);
    }

    AmbientCurveMap curves() override
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return curveMapFrom(latest_);
    }

    int submit(const std::string& json) override { return bridge_.submit(json); }

private:
    std::mutex& mutex_;
    const SettingsSnapshot& latest_;
    CoreBridge& bridge_;
};

// Target of kLaptopUnavailableMessage. The window handler holds it weakly; shutdown() resets it.
struct LaptopMessageTarget {
    std::function<void()> onUnavailable;
};

SliderState buildSlider(const MonitorSnapshot& monitor, const std::string& feature, const ChannelSnapshot& channel,
    bool controllable, const telaviva::ControlsDriver& controls, std::string_view reasonKey)
{
    SliderState slider;
    slider.available = channel.supported && controllable;
    // The user's draft wins while it exists; otherwise show what the hardware reported.
    const telaviva::DraftView view = controls.queryDraft(monitor.id, feature);
    slider.value = view.hasDraft ? view.draft : observedPercent(channel);
    // A rejected draft has already fallen back to the observed value in value.
    slider.failed = view.status == "failed";
    if (!slider.available) {
        slider.reason = Str(reasonKey);
    }
    return slider;
}

// Presence as the flyout and tray show it. With a sensor in the source, the core's presence state decides: present or
// waiting reads as detected, absent as absent, and off or unknown as off. The camera source keeps its own rule. Protection
// off reads as Off; a missing or unknown camera presence reads as absent, as the macOS status item does.
PresenceIcon presenceFor(const Snapshot& snapshot)
{
    const PresenceSnapshot& presence = snapshot.presence;
    if (presence.source != PresenceSource::Camera) {
        if (presence.state == "present" || presence.state == "waiting") {
            return PresenceIcon::Detected;
        }
        if (presence.state == "absent") {
            return PresenceIcon::Absent;
        }
        return PresenceIcon::Off;
    }
    if (!snapshot.settings.presence_protection_enabled) {
        return PresenceIcon::Off;
    }
    const auto& cameraPresence = snapshot.camera.presence;
    if (cameraPresence && *cameraPresence == "present") {
        return PresenceIcon::Detected;
    }
    if (cameraPresence && *cameraPresence == "insufficient_light") {
        return PresenceIcon::LowLight;
    }
    return PresenceIcon::Absent;
}

// "Camera: <status>", the same line the Settings page shows. A sensor suffix, when there is one, follows in parentheses.
std::wstring cameraLine(const std::string& key, const std::optional<std::string>& sensorSuffixKey)
{
    std::wstring line = Str("camera") + L": " + Str("cameraStatus." + key);
    if (sensorSuffixKey) {
        line += L" (" + Str(*sensorSuffixKey) + L")";
    }
    return line;
}

MonitorCardState buildCard(const Snapshot& snapshot, const MonitorSnapshot& monitor,
    const telaviva::ControlsDriver& controls)
{
    // The core marks monitors with a shared EDID as anything but "stable".
    const bool stable = monitor.identityStatus == "stable";
    const bool awake = monitor.displayState != "asleep";
    const bool anySupported = monitor.brightness.supported || monitor.volume.supported;

    MonitorCardState card;
    card.id = monitor.id;
    card.name = toWide(monitor.name);
    card.controllable = stable && awake && anySupported;
    // Protection controls.
    const SettingsSnapshot& settings = snapshot.settings;
    // Followed means the Laptop sets this monitor's brightness now. A sensor-driven monitor keeps its brightness slider.
    const bool followed = monitor.followActive == "laptop";
    card.followed = followed;
    const bool monitorProtected = isMonitorProtected(settings.protection_disabled, monitor.id);
    card.protectionToggleVisible =
        showProtectionToggle(settings.presence_protection_enabled, settings.screensaver_protection_enabled);
    card.protectionOn = monitorProtected;
    card.protectionRowVisible = showProtectionBrightnessRow(
        settings.presence_protection_enabled, settings.screensaver_protection_enabled, monitorProtected);
    card.protectionBrightnessSupported = monitor.brightness.supported;
    const auto target = settings.screensaver_targets.find(monitor.id);
    card.protectionValue = target == settings.screensaver_targets.end() ? 0.0 : target->second;

    // Order matters: the first matching reason is the one the user sees.
    if (!stable) {
        card.status = Str("flyout.status.ambiguous");
    } else if (!awake) {
        card.status = Str("flyout.status.asleep");
    } else if (!anySupported) {
        card.status = Str("flyout.status.unsupported");
    } else if (channelFailed(monitor.brightness) || channelFailed(monitor.volume)) {
        card.status = Str("flyout.status.unavailable");
    } else {
        card.status = Str("flyout.status.ready");
    }

    // The subtitle explains a card that is not plain: how the Laptop or a sensor sets its brightness, or its status when
    // it is not ready. A followed card shows the follow caption even when not ready; otherwise a status that is not ready
    // keeps priority over the sensor captions.
    const std::string followKey = telaviva::followSubtitleKey(monitor.followActive, monitor.sensorFollow);
    const bool ready = card.status == Str("flyout.status.ready");
    if (!followKey.empty() && (followed || ready)) {
        card.subtitle = Str(followKey);
    } else if (!ready) {
        card.subtitle = card.status;
    }

    card.brightness = buildSlider(monitor, "brightness", monitor.brightness, card.controllable, controls,
        "flyout.reason.brightness_unavailable");
    card.volume = buildSlider(monitor, "volume", monitor.volume, card.controllable, controls,
        "flyout.reason.volume_unavailable");
    return card;
}

// The id of the built-in (Laptop) screen card. It is not a DDC monitor id.
constexpr const char* kBuiltinCardId = "builtin";

// The built-in screen card: protection and brightness only, no volume. Its brightness is the Laptop level the
// snapshot carries (ambient.builtin_percent). The slider is disabled while protection holds the screen, while
// the core reports reasons, and while no level is known.
// The text of one built-in notice, empty for none. The flyout card and the Settings page both read it here, so the
// two cannot show different wording.
std::wstring builtInNoticeMessage(BuiltInNotice notice)
{
    switch (notice) {
    case BuiltInNotice::restoreFailed:
        return Str("builtin.notice.restoreFailed");
    case BuiltInNotice::autoBrightnessUnknown:
        return Str("builtin.notice.autoBrightnessUnknown");
    case BuiltInNotice::autoBrightnessNotChanged:
        return Str("builtin.notice.autoBrightnessNotChanged");
    case BuiltInNotice::none:
        break;
    }
    return {};
}

// The note under the Laptop slider. One note at a time, in this order: the restore that failed, the automatic
// brightness setting, then the lock note while the slider is disabled.
std::wstring builtinNoticeText(BuiltInNotice notice, bool locked)
{
    if (notice != BuiltInNotice::none) {
        return builtInNoticeMessage(notice);
    }
    return locked ? Str("builtin.slider.disabledWhileProtected") : std::wstring();
}

MonitorCardState buildBuiltinCard(const Snapshot& snapshot, bool holding, BuiltInNotice notice)
{
    const BuiltinProtectionSnapshot& builtin = snapshot.builtinProtection;
    const SettingsSnapshot& settings = snapshot.settings;

    MonitorCardState card;
    card.id = kBuiltinCardId;
    card.name = Str("builtin.name");
    card.isBuiltin = true;
    card.hideVolume = true;
    card.controllable = true;

    // Protection switch and protection brightness, as for a monitor. The switch writes the whole set (setMonitorProtected).
    const bool protectedOn = isMonitorProtected(settings.protection_disabled, kBuiltinCardId);
    card.protectionToggleVisible =
        showProtectionToggle(settings.presence_protection_enabled, settings.screensaver_protection_enabled);
    card.protectionOn = protectedOn;
    card.protectionRowVisible = showProtectionBrightnessRow(
        settings.presence_protection_enabled, settings.screensaver_protection_enabled, protectedOn);
    card.protectionBrightnessSupported = true;
    const auto target = settings.screensaver_targets.find(kBuiltinCardId);
    card.protectionValue = target == settings.screensaver_targets.end() ? 0.0 : target->second;

    const std::optional<double> level = snapshot.ambient.builtinPercent;
    const bool locked = holding || !builtin.reasons.empty() || !builtin.available;
    card.brightness.available = !locked && level.has_value();
    card.brightness.value = level ? std::clamp(*level, 0.0, 100.0) : 0.0;
    card.notice = builtinNoticeText(notice, locked);
    return card;
}

FlyoutState buildFlyoutState(const Snapshot& snapshot, const telaviva::ControlsDriver& controls, bool builtinHolding,
    BuiltInNotice builtinNotice)
{
    FlyoutState state;
    state.monitors.reserve(snapshot.monitors.size() + 1);
    // The built-in screen comes first, as on macOS, and is listed only while it is protectable and available
    // (the visibility rule).
    if (builtinCardVisible(snapshot.builtinProtection)) {
        state.monitors.push_back(buildBuiltinCard(snapshot, builtinHolding, builtinNotice));
    }
    for (const auto& monitor : snapshot.monitors) {
        state.monitors.push_back(buildCard(snapshot, monitor, controls));
    }

    state.presence = presenceFor(snapshot);
    const PresenceSnapshot& presence = snapshot.presence;
    state.presenceFromSensor = presence.source != PresenceSource::Camera;
    // Low light is the camera's own state, so its banner stays while the camera takes part in presence. It is the same
    // rule as the camera source: protection on and the camera reporting insufficient light.
    const bool cameraTakesPart = presence.source != PresenceSource::Sensor;
    state.cameraLowLight = cameraTakesPart && snapshot.settings.presence_protection_enabled && snapshot.camera.presence &&
        *snapshot.camera.presence == "insufficient_light";

    // The same status key, warning and suffix as the Settings page, from the shared helper.
    const telaviva::CameraStatusText status = telaviva::cameraStatusText(snapshot.camera);
    if (presence.source == PresenceSource::Sensor) {
        // A sensor source replaces the camera line with the presence line, and the camera notice is not shown.
        state.cameraText = Str(telaviva::sensorPresenceKey(presence));
    } else {
        state.cameraText = cameraLine(status.statusKey, status.sensorSuffixKey);
        state.cameraNotice.visible = status.attention;
        state.cameraNotice.permission = status.statusKey == "permission";
        state.cameraNotice.text = state.cameraText;
    }
    // Camera and sensor keeps the camera line and adds the sensor's problem under it, when there is a known one.
    const std::string problemKey = telaviva::presenceProblemKey(presence);
    if (presence.source == PresenceSource::CameraAndSensor && !problemKey.empty()) {
        state.presenceProblem = Str(problemKey);
    }
    state.presenceAttention = presence.source != PresenceSource::Camera && telaviva::presenceNeedsAttention(presence);
    return state;
}

// Shown when the core is not open: no monitors, and the flyout shows its notice.
FlyoutState unavailableState()
{
    FlyoutState state;
    state.coreAvailable = false;
    // No snapshot, so no camera status either; the footer reads unavailable and no warning is shown.
    state.cameraText = cameraLine("unavailable", std::nullopt);
    return state;
}

// The UI thread's queue and liveness flag, shared with the callbacks that run on other threads, so those callbacks
// never read Services. setUiDispatcher fills dispatcher, then sets ready with release order; a poster reads
// dispatcher only after it sees ready. ~AppController clears alive first, so queued work that runs later does nothing.
struct UiHandle {
    std::atomic<bool> ready{ false };
    winrt::Microsoft::UI::Dispatching::DispatcherQueue dispatcher{ nullptr };
    std::shared_ptr<std::atomic<bool>> alive = std::make_shared<std::atomic<bool>>(true);
};

// Queues work to the UI thread. Does nothing before setUiDispatcher. The work runs only while alive is set. Callable
// from any thread.
void postToUi(const UiHandle& ui, std::function<void()> work)
{
    if (!ui.ready.load(std::memory_order_acquire)) {
        return;
    }
    static_cast<void>(ui.dispatcher.TryEnqueue([alive = ui.alive, work = std::move(work)] {
        if (alive->load()) {
            work();
        }
    }));
}

// The update check's timer (ADR 0048). Each arm creates a one-shot DispatcherQueueTimer on the UI thread, as
// OsdController does. The cancel stops that timer on the UI thread too, so no tick arrives after the scheduler
// stops. A tick checks alive first, so none reaches the scheduler once its controller starts to go. The action is the
// scheduler's own timer callback, passed through unchanged.
telaviva::AutoUpdateScheduler::ScheduleFn makeUpdateSchedule(
    winrt::Microsoft::UI::Dispatching::DispatcherQueue const& dispatcher, std::shared_ptr<std::atomic<bool>> alive)
{
    // The last timer that fired. Each tick stores its own timer here, so the timer is not destroyed inside its own
    // Tick even when the scheduler arms the next check from inside the action. The tick holds the slot weakly, so the
    // timer does not keep itself alive after the schedule is gone.
    auto firedSlot = std::make_shared<winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer>(nullptr);
    return [dispatcher, alive = std::move(alive), firedSlot](std::chrono::seconds delay, std::function<void()> action)
               -> telaviva::AutoUpdateScheduler::Cancel {
        // A zero interval may never fire, so a check that is due at once waits 1 ms.
        const std::chrono::milliseconds interval = std::max(
            std::chrono::duration_cast<std::chrono::milliseconds>(delay), std::chrono::milliseconds{ 1 });
        winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer timer = dispatcher.CreateTimer();
        timer.Interval(winrt::Windows::Foundation::TimeSpan{ interval.count() * kTicksPerMillisecond });
        timer.IsRepeating(false);
        timer.Tick([alive, action = std::move(action), firedWeak = std::weak_ptr<winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer>(firedSlot)](
                       winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer const& sender,
                       winrt::Windows::Foundation::IInspectable const&) {
            sender.Stop();
            if (const auto slot = firedWeak.lock()) {
                *slot = sender;
            }
            if (alive->load()) {
                action();
            }
        });
        timer.Start();
        return [timer] { timer.Stop(); };
    };
}

}  // namespace

namespace {

// The sensor point session reaches the controller's brightness and submit paths through this adapter, on the UI thread.
class ControllerSensorPointMonitor final : public telaviva::ISensorPointMonitor {
public:
    explicit ControllerSensorPointMonitor(telaviva::host::ISettingsHost& host) : host_(host) {}

    std::optional<double> brightnessPercent(const std::string& monitorId) override
    {
        return host_.monitorBrightnessPercent(monitorId);
    }
    void setBrightness(const std::string& monitorId, double percent) override { host_.setMonitorBrightness(monitorId, percent); }
    void submit(const std::string& json) override { host_.submit(json); }

private:
    telaviva::host::ISettingsHost& host_;
};

}  // namespace

// Members are built in declaration order. The explicit teardown in ~AppController
// depends on it, so keep the order.
struct AppController::Services {
    AppPaths paths;
    Diagnostics diagnostics{ paths.logFile() };
    std::function<void(FlyoutState)> onFlyoutState;
    std::function<void()> onOpenSettings;
    std::function<void()> onQuit;
    Win32DisplayCatalog catalog;
    Dxva2PortProvider ports;
    SystemSleeper sleeper;
    ThreadpoolScheduler scheduler;
    SystemClock clock;
    std::unique_ptr<CoreBridge> bridge;
    std::unique_ptr<BridgeSubmitter> submitter;
    std::unique_ptr<ThreadExecutor> executor;
    std::unique_ptr<DdcController> ddc;
    // The core controls handle and the driver that owns the slider, key and draft state. The driver
    // listens to ddc for discovery, so it is built after it. Used by publish() and the UI thread.
    std::unique_ptr<telaviva::CoreControlsApi> controlsApi;
    std::unique_ptr<telaviva::ControlsDriver> controls;
    // Monitor id to connection generation, from the latest snapshot. Written and read under keyMutex.
    std::map<std::string, uint64_t> keyConnectionGenerations;

    // ---- Protection brightness slider. Ticks only store the newest value per monitor; one trailing
    // timer submits them with the latest settings. submitMutex is held across a submission, so shutdown
    // and a flush wait for it. Cancelling a timer happens outside every lock, since cancel waits for a
    // running callback that takes submitMutex. ----
    std::mutex protectionSubmitMutex;
    std::mutex protectionMutex;
    std::map<std::string, double> protectionPending;
    std::optional<TimerId> protectionTimer;
    uint64_t protectionToken = 0;  // bumped on every arm and flush, so a stale callback does nothing
    bool protectionAccepting = true;

    // ---- Laptop slider (setBuiltinBrightness). Only the newest value is kept. One worker on the scheduler thread
    // writes it, and writes again when a newer value arrived meanwhile, so at most one write is in flight.
    // builtinMutex is never held across a write, and a timer is cancelled outside it. ----
    std::mutex builtinMutex;
    std::optional<double> builtinPending;
    // True while the worker is scheduled or running, so no second timer is armed.
    bool builtinArmed = false;
    bool builtinAccepting = true;
    // The armed timer. The worker clears it when it stops, so only a timer that may still run is held here.
    std::optional<TimerId> builtinTimer;

    // Scheduler thread. Writes the newest value until none is pending, then disarms.
    void writeBuiltinPending()
    {
        for (;;) {
            double value = 0.0;
            {
                std::lock_guard<std::mutex> lock(builtinMutex);
                if (!builtinAccepting || !builtinPending) {
                    builtinPending.reset();
                    builtinArmed = false;
                    builtinTimer.reset();
                    return;
                }
                value = *builtinPending;
                builtinPending.reset();
            }
            if (!builtinWritable()) {
                continue;
            }
            wmiPanel->setPercent(value);
        }
    }

    // Checked at write time, not only when the slider moves: a hold or a reason may have started since.
    bool builtinWritable()
    {
        if (builtInProtection->isHolding()) {
            return false;
        }
        std::lock_guard<std::mutex> lock(settingsMutex);
        const BuiltinProtectionSnapshot& builtin = latestSnapshot.builtinProtection;
        return builtinCardVisible(builtin) && builtin.reasons.empty();
    }

    // Stops the Laptop slider: later values are dropped, and a write already running finishes before this returns
    // (cancel waits for a running callback). Called before the panel's restore and before the panel is destroyed.
    void stopBuiltinWrites()
    {
        std::optional<TimerId> timer;
        {
            std::lock_guard<std::mutex> lock(builtinMutex);
            builtinAccepting = false;
            builtinPending.reset();
            timer = builtinTimer;
        }
        if (timer.has_value()) {
            scheduler.cancel(*timer);
        }
    }

    // ---- Laptop follow and ambient calibration (T117-T132, T164-T168). Built after the controls and before
    // the session and power callbacks, which refer to them. Used by publish() and by the UI thread. ----
    Win32LaptopEnvironment laptopEnvironment;
    std::unique_ptr<WmiPanel> wmiPanel;
    std::unique_ptr<LaptopPanelFollower> laptopFollower;
    Win32PowerSettings powerSettings;
    std::unique_ptr<AdaptiveBrightness> adaptive;
    std::unique_ptr<AutoBrightnessOwner> autoBrightness;
    // Declared after the panel, the follower and the owner it uses, so it is destroyed before all of them.
    std::unique_ptr<BuiltInProtection> builtInProtection;
    std::unique_ptr<CalibrationSession> calibrationSession;
    std::unique_ptr<PanelAdapter> calibrationPanel;
    std::unique_ptr<FollowPauseAdapter> calibrationFollow;
    std::unique_ptr<MonitorsAdapter> calibrationMonitors;
    std::unique_ptr<SettingsAdapter> calibrationSettings;
    std::unique_ptr<AmbientCalibrationController> calibration;
    // The trial session of the sensor point dialog: the last one begun, open or ended. Shutdown ends it while the monitor
    // writes and the bridge still run.
    std::shared_ptr<telaviva::SensorPointSession> sensorPoint;
    // Gate for the follower, as for the screensaver: publish() runs on the snapshot thread, and
    // shutdown() clears laptopAccepting under laptopMutex before it stops the follower.
    std::mutex laptopMutex;
    bool laptopAccepting = true;
    std::optional<bool> laptopFollowSent;
    // Snapshot thread only, under laptopMutex: availability at the last publish, for the drop check.
    bool laptopAvailable = false;
    HWND uiWindow = nullptr;
    // Held weakly by the window handler for kLaptopUnavailableMessage. shutdown() resets it.
    std::shared_ptr<LaptopMessageTarget> laptopTarget;
    // Written by publish() under settingsMutex, read by laptopStatus().
    LaptopStatus latestLaptop;
    // The built-in notice the flyout shows. Written under settingsMutex by publish() and by the retry callback, read by
    // builtInNoticeText(), so the Settings page never waits on the protection controller's lock.
    BuiltInNotice latestBuiltinNotice = BuiltInNotice::none;

    std::shared_ptr<SessionEvents> session;
    // Written on the core's snapshot thread and read by the Settings pages on the UI thread.
    // The camera cache is written by refreshCameras on a worker thread.
    std::mutex settingsMutex;
    SettingsSnapshot latestSettings;
    // Set by the first publish under settingsMutex. Until then latestSettings is the default, whose
    // empty protection_disabled would clear every opt-out if a page saved it.
    bool settingsPublished = false;
    Snapshot latestSnapshot;
    std::vector<CameraInfo> cameraCache;
    // Declared before launchAtLogin, which refers to it.
    RunKeyRegistry runKey;
    std::unique_ptr<LaunchAtLogin> launchAtLogin;
    // Presence pipeline. Its callbacks submit through the bridge, so ~AppController
    // tears these down before the bridge.
    TvInferenceApi inference;
    DxgiAdapterCatalog adapters;
    InferenceFailureStore failures{ paths.root() };
    SystemPowerStatusReader powerReader;
    SystemScreensaverProbe screensaverProbe;
    // Screensaver absence action (T027). The OS wrapper owns the blank screensaver process and its exit wait. It is
    // reset in shutdown() once the monitor is disabled, because the probe reads it and its exit callback polls the monitor.
    RegistryScreensaverConfigReader screensaverConfig;
    std::unique_ptr<Win32ScreensaverOs> screensaverOs;
    std::unique_ptr<ScreensaverStarter> screensaverStarter;
    // The monitor and the lock coordinator read the screensaver through this: the SPI state, or the owned blank process.
    std::unique_ptr<CompositeScreensaverProbe> screensaverComposite;
    std::unique_ptr<InferenceHost> analyzer;
    // The inference_device value last given to the analyzer. Only applyInferenceDevice touches it:
    // startup, before the snapshot sink is added, and then the snapshot thread alone.
    std::string appliedInferenceDevice = "auto";
    std::unique_ptr<MediaCaptureBackend> camera;
    std::unique_ptr<CoreLifecycleApi> lifecycle;
    std::unique_ptr<CameraLifecycleDriver> driver;
    // Held weakly by the window handler, so the handler drops out once this is reset.
    std::shared_ptr<PowerEvents> power;
    std::unique_ptr<ScreensaverMonitor> screensaver;
    // publish() runs on the bridge worker thread and calls setEnabled, while shutdown()
    // disables the monitor from the UI thread. The mutex serializes the two, and the flag
    // stops publish() from touching the monitor after shutdown began.
    std::mutex screensaverMutex;
    bool screensaverAccepting = true;
    bool screensaverEnabled = false;

    // ---- Keep awake with presence. Built in the constructor before the session, power and screensaver
    // callbacks, which reach them through weak copies. Declared after the screensaver probe, the scheduler
    // and the clock they use, so they are destroyed before those. Reset in ~AppController after the bridge join. ----
    std::shared_ptr<Win32KeepAwakeBackend> keepAwakeBackend;
    std::shared_ptr<KeepAwakeController> keepAwake;

    // ---- Efficiency mode (T101). Built and used on the UI thread only. ----
    Win32Efficiency efficiency;
    std::unique_ptr<EfficiencyController> efficiencyController;
    // Flyout and Settings windows shown now.
    uint32_t visibleWindows = 0;
    // The controller is not thread-safe, and the hook thread is exempted from publish() on the
    // snapshot thread. Every call into efficiencyController takes this lock. It is taken inside
    // keyMutex, never the other way round.
    std::mutex efficiencyMutex;

    // ---- Volume and mute keys (T112). Shutdown stops them before the bridge drains. ----
    // The hook callback runs on the hook thread: it reads keyRoute and pushes keyQueue through
    // keyPolicy, and signals keyWake only for a swallowed key. keyConsumer wakes on keyWake,
    // hands each key to the controls driver and updates audioOwner. Nothing else calls the
    // controls for keys.
    KeyRoutePublisher keyRoute;
    KeyEventQueue keyQueue;
    KeyHookPolicy keyPolicy{ keyRoute, keyQueue };
    std::unique_ptr<Win32KeyHook> keyHook;
    std::unique_ptr<KeyHookController> keyHookController;
    std::unique_ptr<Win32AudioEndpoints> audioEndpoints;
    std::unique_ptr<PnpMonitorContainers> monitorContainers;
    std::unique_ptr<AudioOwner> audioOwner;
    HANDLE keyWake = nullptr;
    std::thread keyConsumer;
    std::atomic<bool> keyStop{ false };
    std::atomic<bool> keyPathLogged{ false };
    // Guards keyAccepting and the key fields below, and the hook controller calls.
    // Never held across a core call, so the core may call publish() while a command runs.
    std::mutex keyMutex;
    bool keyAccepting = true;
    bool keyHookWanted = false;
    std::optional<std::string> keyOwner;
    // Owner monitor the controls were last configured with; empty when none. Read by the consumer for traces.
    std::string keyControlsOwner;
    std::vector<std::string> keyMonitorIds;
    bool keyMonitorsDirty = false;
    // Hook thread id last exempted from Efficiency mode; 0 when none.
    uint32_t keyExemptThread = 0;
    // Set in the constructor only when TELAVIVA_LOG_LEVEL asks for debug; empty otherwise.
    std::function<void(const std::string&)> trace;

    // ---- On-screen indicator, volume only. setOsd sets osd once, on the UI thread, before start(). Every
    // other read copies osd under osdMutex, so a null osd means nothing runs. osdMonitorId is the monitor the
    // indicator was last shown for, read and written under osdMutex. ----
    std::mutex osdMutex;
    std::shared_ptr<OsdController> osd;
    std::string osdMonitorId;

    // ---- Update check, DDC brightness recovery and lock on absence. Their timers and callbacks run on the UI thread.
    // ui is set once by setUiDispatcher, before start(). Every field below is read and written on the UI thread only.
    // A call from another thread goes through runOnUi or postToUi, which queue it. No mutex. ----
    std::shared_ptr<UiHandle> ui = std::make_shared<UiHandle>();

    // Background update check (ADR 0048). The scheduler is declared after the preferences it reads, so it goes first.
    std::unique_ptr<telaviva::RegistryUpdatePreferences> updatePreferences;
    std::unique_ptr<telaviva::AutoUpdateScheduler> autoUpdate;

    // DDC brightness recovery (ADR 0044). The controller holds the schedule and the state. recoveryTimer is the armed
    // timer. recoveryFired holds the timer whose tick runs or ran last, so a timer is never destroyed inside its own
    // tick. Each timer carries the controller generation that was current when it started, so a stale tick does nothing.
    std::unique_ptr<telaviva::BrightnessRecoveryController> brightnessRecovery;
    winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer recoveryTimer{ nullptr };
    std::shared_ptr<winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer> recoveryFired =
        std::make_shared<winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer>(nullptr);

    // Lock on absence (ADR 0041). The coordinator is thread-safe, and its result sink submits through the bridge, as
    // the keep-awake report does. It is built after the bridge and reset in shutdown(), before the bridge drains.
    telaviva::WorkStationLocker sessionLocker;
    std::unique_ptr<telaviva::LockCoordinator> lockCoordinator;

    // ---- Home Assistant sensors (T027). Built in the constructor, before the session and power callbacks, which reach it
    // through s.sensors. It creates no session until a snapshot carries a sensor configuration; stop() ends it in
    // shutdown(), before the bridge drains, and it is reset after the snapshot thread has been joined. ----
    std::unique_ptr<SensorService> sensors;

    // Runs work on the UI thread: at once when the caller is already there, otherwise queued. A queued call checks
    // alive first. Does nothing before setUiDispatcher.
    void runOnUi(std::function<void()> work)
    {
        if (!ui->ready.load(std::memory_order_acquire)) {
            return;
        }
        if (ui->dispatcher.HasThreadAccess()) {
            if (ui->alive->load()) {
                work();
            }
            return;
        }
        postToUi(*ui, std::move(work));
    }

    // Arms the recovery's one-shot timer on the UI thread. The timer it replaces is stopped first. The tick hands back
    // the generation that was current when this timer started, so a tick from a stopped or replaced timer does nothing.
    void startRecoveryTimer(std::chrono::milliseconds delay)
    {
        const std::uint64_t generation = brightnessRecovery->generation();
        winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer timer = ui->dispatcher.CreateTimer();
        timer.Interval(winrt::Windows::Foundation::TimeSpan{ delay.count() * kTicksPerMillisecond });
        timer.IsRepeating(false);
        timer.Tick([this, alive = ui->alive, firedWeak = std::weak_ptr<winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer>(recoveryFired), generation](
                       winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer const& sender,
                       winrt::Windows::Foundation::IInspectable const&) {
            sender.Stop();
            if (const auto slot = firedWeak.lock()) {
                *slot = sender;
            }
            if (alive->load()) {
                brightnessRecovery->onTimerTick(generation);
            }
        });
        if (recoveryTimer) {
            recoveryTimer.Stop();
        }
        recoveryTimer = timer;
        timer.Start();
    }

    // Stops the armed recovery timer and releases it. A running tick is safe: recoveryFired still holds that timer.
    void stopRecoveryTimer()
    {
        if (recoveryTimer) {
            recoveryTimer.Stop();
            recoveryTimer = nullptr;
        }
    }

    // UI thread only. Stores the update check switch and re-arms the check only when the store accepted the value.
    // Returns false when nothing was stored, which includes a controller that is shutting down.
    bool storeAutoUpdateSwitch(bool enabled)
    {
        if (stopped || !autoUpdate) {
            return false;
        }
        if (!updatePreferences->setAutoCheckEnabled(enabled)) {
            return false;
        }
        autoUpdate->preferenceChanged();
        return true;
    }

    // Stops the update check and the brightness recovery. Called from shutdown on the UI thread, where their timers run.
    void stopUiTimers()
    {
        if (autoUpdate) {
            autoUpdate->stop();
        }
        brightnessRecovery->stop();
    }

    bool stopped = false;

    // Gives the analyzer the stored device when it differs from the last one applied. The value is
    // passed as a copy taken under settingsMutex, so setPreference runs without that lock held.
    void applyInferenceDevice(const std::string& value)
    {
        if (!analyzer || value == appliedInferenceDevice) {
            return;
        }
        appliedInferenceDevice = value;
        analyzer->setPreference(value);
    }

    // Runs on the core's snapshot thread after each accepted revision.
    void publish(const Snapshot& snapshot)
    {
        std::string inferenceDevice;
        {
            std::lock_guard<std::mutex> lock(settingsMutex);
            latestSettings = snapshot.settings;
            latestSnapshot = snapshot;
            settingsPublished = true;
            inferenceDevice = latestSettings.inference_device;
        }
        applyInferenceDevice(inferenceDevice);
        ddc->onSnapshot(snapshot);
        controls->observe(snapshot);
        // While the indicator is visible, it follows the value of the monitor it shows. Nothing runs while hidden.
        std::string shownMonitor;
        {
            std::lock_guard<std::mutex> lock(osdMutex);
            shownMonitor = osdMonitorId;
        }
        refreshOsdVolume(shownMonitor);
        driver->onSnapshot(snapshot);
        {
            std::lock_guard<std::mutex> lock(screensaverMutex);
            // Keep awake needs the screensaver state too, and the screensaver absence action needs the monitor to
            // report the end of the screensaver it started, so the monitor runs for any of the three.
            const bool enabled = snapshot.settings.screensaver_protection_enabled || snapshot.settings.keep_awake_with_presence ||
                (snapshot.settings.lock_on_absence && snapshot.settings.absence_action == "screensaver");
            if (screensaverAccepting && enabled != screensaverEnabled) {
                screensaverEnabled = enabled;
                screensaver->setEnabled(enabled);
            }
        }
        // Laptop follow and built-in protection. Gated like the screensaver: shutdown() clears laptopAccepting
        // before it stops the follower, and the protection and calibration objects are not touched after that.
        bool builtinHolding = false;
        BuiltInNotice builtinNotice = BuiltInNotice::none;
        bool calibrationLive = false;
        {
            std::lock_guard<std::mutex> lock(laptopMutex);
            if (laptopAccepting && laptopFollower) {
                const bool follow = snapshot.settings.ambient_follow_enabled;
                if (laptopFollowSent != follow) {
                    laptopFollowSent = follow;
                    laptopFollower->setFollowEnabled(follow);
                }
                const BuiltinProtectionSnapshot& builtin = snapshot.builtinProtection;
                laptopFollower->setProtectionEnabled(builtin.protectable && builtin.protected_);
                builtInProtection->reconcile(builtin);
                builtinHolding = builtInProtection->isHolding();
                builtinNotice = builtInProtection->notice();
                calibrationLive = true;
                const LaptopReason reason = laptopFollower->reason();
                const bool available = reason == LaptopReason::None;
                // The lid and display callbacks run on the UI thread, so a drop seen here is posted, not acted on.
                if (laptopAvailable && !available && uiWindow != nullptr) {
                    PostMessageW(uiWindow, kLaptopUnavailableMessage, 0, 0);
                }
                laptopAvailable = available;
                LaptopStatus status;
                status.available = available;
                status.reason = laptopReasonString(reason);
                status.following = snapshot.ambient.active;
                status.calibrating = snapshot.ambient.calibrating;
                status.panelPercent = snapshot.ambient.builtinPercent;
                std::lock_guard<std::mutex> settingsLock(settingsMutex);
                latestLaptop = std::move(status);
                latestBuiltinNotice = builtinNotice;
            }
        }
        // Completes a pending monitor restore of the calibration. Outside every lock, as its header requires.
        if (calibrationLive) {
            calibration->onSnapshot();
        }
        // Volume keys. The hook follows the setting; the route and the monitor list follow the snapshot.
        std::vector<std::string> monitorIds;
        monitorIds.reserve(snapshot.monitors.size());
        for (const auto& monitor : snapshot.monitors) {
            monitorIds.push_back(monitor.id);
        }
        std::optional<std::string> owner;
        {
            std::lock_guard<std::mutex> lock(keyMutex);
            if (keyAccepting) {
                const bool enabled = keyWake != nullptr && snapshot.settings.hardware_keys_enabled;
                if (enabled != keyHookWanted) {
                    keyHookWanted = enabled;
                    keyHookController->setEnabled(enabled);
                }
                // The hook thread runs at normal quality, once per thread id, so a reinstall that
                // changes the thread is exempted too. Efficiency mode is never fought (controller).
                const uint32_t hookThread = keyHook->threadId();
                if (keyHook->isInstalled() && hookThread != 0 && hookThread != keyExemptThread) {
                    keyExemptThread = hookThread;
                    std::lock_guard<std::mutex> efficiencyLock(efficiencyMutex);
                    efficiencyController->registerExemptThread(hookThread);
                }
                if (monitorIds != keyMonitorIds) {
                    keyMonitorIds = monitorIds;
                    keyMonitorsDirty = true;
                }
                // Connection generations for the key path: the owner's generation is passed with each key.
                keyConnectionGenerations.clear();
                for (const auto& monitor : snapshot.monitors) {
                    keyConnectionGenerations[monitor.id] = monitor.generation;
                }
                owner = keyOwner;
            }
        }
        routeKeys(snapshot, owner);

        // Lock on absence. The coordinator runs on the UI thread, so the block is handed over there. It ignores every
        // stage other than requested, so only a requested block is sent.
        if (snapshot.lock.requested) {
            runOnUi([this, lock = snapshot.lock] {
                if (lockCoordinator) {
                    lockCoordinator->onSnapshotLock(lock);
                }
            });
        }

        setLanguage(snapshot.settings.locale);
        if (onFlyoutState) {
            onFlyoutState(buildFlyoutState(snapshot, *controls, builtinHolding, builtinNotice));
        }
    }

    // ---- On-screen indicator, volume only. Called from the key consumer, the draft observer and publish(),
    // never from the hook thread and never with keyMutex held. ----

    // The content for one monitor's volume: the draft while one exists (a failed draft falls back), else the
    // confirmed value of the latest snapshot. Nullopt when the monitor is not in that snapshot or no value is known.
    // Takes settingsMutex and, inside queryDraft, the controls driver's own lock; never keyMutex.
    std::optional<telaviva::OsdContent> resolveOsdVolume(const std::string& monitorId)
    {
        std::string name;
        std::optional<double> confirmed;
        bool found = false;
        {
            std::lock_guard<std::mutex> lock(settingsMutex);
            for (const MonitorSnapshot& monitor : latestSnapshot.monitors) {
                if (monitor.id != monitorId) {
                    continue;
                }
                found = true;
                // The name the popup card shows, or the id when the core sent none.
                name = monitor.name.empty() ? monitor.id : monitor.name;
                // The same rule as observedPercent(monitorId) for brightness: no value without observed or raw.
                if (monitor.volume.observed || monitor.volume.raw) {
                    confirmed = observedPercent(monitor.volume);
                }
                break;
            }
        }
        if (!found) {
            return std::nullopt;
        }
        // The same draft query buildSlider makes for the volume slider.
        const telaviva::DraftView view = controls->queryDraft(monitorId, "volume");
        const std::optional<double> draft = view.hasDraft ? std::optional<double>(view.draft) : std::nullopt;
        const std::optional<double> value = telaviva::osdResolveValue(draft, view.status == "failed", confirmed);
        if (!value) {
            return std::nullopt;
        }
        return telaviva::OsdContent{ monitorId, name, *value };
    }

    // Pushes the volume value of monitorId to the indicator, but only while the indicator is visible and shows
    // that monitor. Nothing is resolved while it is hidden or unset.
    void refreshOsdVolume(const std::string& monitorId)
    {
        std::shared_ptr<OsdController> indicator;
        {
            std::lock_guard<std::mutex> lock(osdMutex);
            if (!osd || monitorId != osdMonitorId) {
                return;
            }
            indicator = osd;
        }
        if (!indicator->visible()) {
            return;
        }
        const std::optional<telaviva::OsdContent> content = resolveOsdVolume(monitorId);
        if (content) {
            indicator->update(monitorId, content->value);
        }
    }

    // Shows the volume indicator for a volume or mute key that the controls consumed and acted on, on ownerMonitorId.
    // Called on the key consumer after controls->keyAnswer returns, with no lock held. Nothing runs while osd is null.
    void showOsdForKey(bool mute, const std::string& ownerMonitorId)
    {
        std::shared_ptr<OsdController> indicator;
        {
            std::lock_guard<std::mutex> lock(osdMutex);
            indicator = osd;
        }
        if (!indicator) {
            return;
        }
        bool volumeEnabled = false;
        {
            std::lock_guard<std::mutex> lock(settingsMutex);
            volumeEnabled = latestSettings.osd_volume_enabled;
        }
        const telaviva::OsdFeature feature = mute ? telaviva::OsdFeature::Mute : telaviva::OsdFeature::Volume;
        if (!telaviva::osdShouldShow(telaviva::OsdOrigin::Key, feature, true, volumeEnabled)) {
            return;
        }
        const std::optional<telaviva::OsdContent> content = resolveOsdVolume(ownerMonitorId);
        if (!content) {
            return;
        }
        {
            std::lock_guard<std::mutex> lock(osdMutex);
            osdMonitorId = ownerMonitorId;
        }
        indicator->show(*content);
    }

    // ---- Volume keys: helpers. Called from publish(), the audio owner callback and keyConsumer. ----

    // Publishes the route to the hook, then configures the controls with the owner and the settings.
    // The route is published under keyMutex. The controls call is a core call, so it is made after
    // keyMutex is released; it is safe from the snapshot thread and from audio callbacks.
    void routeKeys(const Snapshot& snapshot, const std::optional<std::string>& owner)
    {
        // Windows has no brightness keys, so the volume step serves both.
        const double step = static_cast<double>(snapshot.settings.volume_key_step);
        bool enabled = false;
        std::string ownerMonitorId;
        {
            std::lock_guard<std::mutex> lock(keyMutex);
            if (!keyAccepting) {
                return;
            }
            const MonitorSnapshot* monitor = nullptr;
            if (owner) {
                for (const auto& candidate : snapshot.monitors) {
                    if (candidate.id == *owner) {
                        monitor = &candidate;
                        break;
                    }
                }
            }
            const bool hasOwner = monitor != nullptr;
            const bool volumeSupported = hasOwner && monitor->volume.supported;
            const bool displayAwake = hasOwner && monitor->displayState != "asleep";

            enabled = snapshot.settings.hardware_keys_enabled;
            ownerMonitorId = hasOwner ? monitor->id : std::string{};
            keyControlsOwner = ownerMonitorId;

            KeyRoute route;
            route.hasOwner = hasOwner;
            route.volumeSupported = volumeSupported;
            route.displayAwake = displayAwake;
            route.version = snapshot.revision;
            keyRoute.publish(route);
            if (keyWake != nullptr) {
                SetEvent(keyWake);
            }
        }
        // An empty owner id clears the owner in the controls.
        controls->configure(step, step, enabled,
            std::optional<std::optional<std::string>>(ownerMonitorId.empty()
                    ? std::optional<std::string>{}
                    : std::optional<std::string>(ownerMonitorId)));
    }

    // Audio owner callback. Runs on an audio system thread, or on the thread that calls refresh().
    void onKeyOwnerChanged(std::optional<std::string> owner)
    {
        Snapshot snapshot;
        {
            std::lock_guard<std::mutex> lock(settingsMutex);
            snapshot = latestSnapshot;
        }
        {
            std::lock_guard<std::mutex> lock(keyMutex);
            if (!keyAccepting) {
                return;
            }
            keyOwner = owner;
        }
        routeKeys(snapshot, owner);
    }

    // Device interface path for the audio owner. The snapshot carries the DisplayConfig
    // monitorDevicePath the catalog reported, so the lookup needs no catalog call.
    std::optional<std::wstring> monitorDevicePath(const std::string& monitorId)
    {
        std::string path;
        {
            std::lock_guard<std::mutex> lock(settingsMutex);
            for (const auto& monitor : latestSnapshot.monitors) {
                if (monitor.id == monitorId) {
                    path = monitor.connectionPath;
                    break;
                }
            }
        }
        if (path.empty()) {
            // Once per session: the owner is asked again on every monitor or default-output change.
            if (!keyPathLogged.exchange(true)) {
                diagnostics.log(LogLevel::Error,
                    "volume keys: a monitor has no device path, so its audio owner cannot be read");
            }
            return std::nullopt;
        }
        return toWide(path);
    }

    // Body of keyConsumer. Exits once keyStop is set and keyWake is signalled.
    void runKeyConsumer()
    {
        for (;;) {
            WaitForSingleObject(keyWake, INFINITE);
            if (keyStop.load()) {
                return;
            }

            // Called without keyMutex: the owner callback takes it.
            std::optional<std::vector<std::string>> monitorIds;
            {
                std::lock_guard<std::mutex> lock(keyMutex);
                if (keyMonitorsDirty) {
                    monitorIds = keyMonitorIds;
                    keyMonitorsDirty = false;
                }
            }
            if (monitorIds) {
                audioOwner->onMonitorsChanged(*monitorIds);
            }

            KeyQueueEntry entry{};
            while (keyQueue.pop(entry)) {
                // The key names the controls core uses for the volume and mute keys.
                std::string name;
                if (entry.vk == telaviva::kVkVolumeUp) {
                    name = "volume_up";
                } else if (entry.vk == telaviva::kVkVolumeDown) {
                    name = "volume_down";
                } else {
                    name = "mute";
                }
                const bool down = entry.isKeyDown;
                const bool repeat = entry.isRepeat;
                const bool fine = entry.shiftDown;
                if (trace) {
                    trace("keys: event vk=" + std::to_string(entry.vk) + " down=" + (down ? "1" : "0") +
                        " repeat=" + (repeat ? "1" : "0") + " shift=" + (fine ? "1" : "0"));
                }
                // The owner and its connection generation are read under keyMutex. The key itself goes to
                // the controls without it, since the core call may submit commands.
                bool accepting = false;
                std::optional<telaviva::KeyOwnerRef> owner;
                std::string traceOwner;
                {
                    std::lock_guard<std::mutex> lock(keyMutex);
                    accepting = keyAccepting;
                    if (accepting && keyOwner) {
                        const auto found = keyConnectionGenerations.find(*keyOwner);
                        if (found != keyConnectionGenerations.end()) {
                            owner = telaviva::KeyOwnerRef{ *keyOwner, found->second };
                        }
                    }
                    traceOwner = keyControlsOwner;
                }
                if (!accepting) {
                    continue;
                }
                // The hook thread has already decided to swallow the key from the route, so the
                // consume result is traced only.
                const telaviva::KeyAnswer answer = controls->keyAnswer(name, down, repeat, fine, owner);
                if (trace) {
                    trace("keys: controls consume=" + std::string(answer.consume ? "yes" : "no") + " owner=" +
                        (traceOwner.empty() ? std::string("none") : traceMonitor(traceOwner)));
                }
                // A consumed volume or mute key shows the indicator on its owner, on key-down events. Autorepeat
                // shows it too, but only while the core still acts on it: a repeat the core consumed and cancelled
                // (acted false) writes nothing and shows nothing. Key-up never shows it. This is the consumer
                // thread, not the hook thread, and no lock is held here.
                if (answer.consume && answer.acted && owner && down) {
                    showOsdForKey(name == "mute", owner->monitorId);
                }
            }
        }
    }

    // Shutdown order for the volume keys: the hook (joined on destruction), then the consumer,
    // then the audio owner and its adapters. All of it runs before the bridge drains.
    void stopKeys()
    {
        {
            std::lock_guard<std::mutex> lock(keyMutex);
            keyAccepting = false;
            keyHookWanted = false;
            // Routes no more keys: the hook is uninstalled before its thread is joined below.
            keyHookController->setEnabled(false);
        }
        keyHookController.reset();
        // Joins the hook thread, so no hook callback runs after this.
        keyHook.reset();
        keyStop = true;
        if (keyWake != nullptr) {
            SetEvent(keyWake);
        }
        if (keyConsumer.joinable()) {
            keyConsumer.join();
        }
        audioOwner.reset();
        monitorContainers.reset();
        audioEndpoints.reset();
        if (keyWake != nullptr) {
            CloseHandle(keyWake);
            keyWake = nullptr;
        }
    }

    // ---- Protection brightness slider (see protectionMutex). UI thread for the queue and flush calls. ----

    // Records the newest value for the monitor and re-arms the one trailing timer.
    void queueProtectionBrightness(const std::string& monitorId, double value)
    {
        std::optional<TimerId> previous;
        {
            std::lock_guard<std::mutex> lock(protectionMutex);
            if (!protectionAccepting) {
                return;
            }
            protectionPending[monitorId] = value;
            previous = protectionTimer;
            protectionTimer.reset();
            const uint64_t token = ++protectionToken;
            const TimerId timer = scheduler.scheduleOnce(kProtectionDelay, toleranceFor(kProtectionDelay),
                [this, token] { onProtectionTimer(token); });
            if (timer != kInvalidTimerId) {
                protectionTimer = timer;
            }
        }
        if (previous.has_value()) {
            scheduler.cancel(*previous);
        }
    }

    // Writes every waiting value in one settings submission. Pass closing=true from shutdown, which
    // also stops later values from being queued. Runs on the UI thread or the scheduler thread.
    void flushProtection(bool closing)
    {
        std::optional<TimerId> timer;
        std::map<std::string, double> batch;
        {
            std::lock_guard<std::mutex> submitLock(protectionSubmitMutex);
            {
                std::lock_guard<std::mutex> lock(protectionMutex);
                batch.swap(protectionPending);
                timer = protectionTimer;
                protectionTimer.reset();
                ++protectionToken;
                if (closing) {
                    protectionAccepting = false;
                }
            }
            submitProtection(batch);
        }
        if (timer.has_value()) {
            scheduler.cancel(*timer);
        }
    }

    void onProtectionTimer(uint64_t token)
    {
        std::lock_guard<std::mutex> submitLock(protectionSubmitMutex);
        std::map<std::string, double> batch;
        {
            std::lock_guard<std::mutex> lock(protectionMutex);
            if (!protectionAccepting || token != protectionToken) {
                return;
            }
            batch.swap(protectionPending);
            protectionTimer.reset();
        }
        submitProtection(batch);
    }

    // Caller holds protectionSubmitMutex and not protectionMutex. The settings come from the latest copy.
    void submitProtection(const std::map<std::string, double>& batch)
    {
        if (batch.empty()) {
            return;
        }
        SettingsSnapshot current;
        {
            std::lock_guard<std::mutex> lock(settingsMutex);
            current = latestSettings;
        }
        SettingsDraft draft = draftFromSnapshotSettings(current);
        for (const auto& [monitorId, value] : batch) {
            draft.screensaverTargets[monitorId] = value;
        }
        bridge->submit(buildSettingsPayload(draft));
    }
};

AppController::AppController(PlatformWindow& window, std::function<void(FlyoutState)> onFlyoutState,
    std::function<void()> onOpenSettings, std::function<void()> onQuit)
    : services_(std::make_unique<Services>())
{
    Services& s = *services_;
    s.onFlyoutState = std::move(onFlyoutState);
    s.onOpenSettings = std::move(onOpenSettings);
    s.onQuit = std::move(onQuit);

    // TELAVIVA_LOG_LEVEL=debug or info raises the level for this run, error lowers it to errors only;
    // any other value keeps the default, Notice.
    const std::string requestedLevel = requestedLogLevel();
    const bool traceDebug = requestedLevel == "debug";
    if (traceDebug) {
        s.diagnostics.setLevel(LogLevel::Debug);
    } else if (requestedLevel == "info") {
        s.diagnostics.setLevel(LogLevel::Info);
    } else if (requestedLevel == "error") {
        s.diagnostics.setLevel(LogLevel::Error);
    }
    if (traceDebug || requestedLevel == "info") {
        s.diagnostics.log(LogLevel::Error, "log level: " + requestedLevel + " (TELAVIVA_LOG_LEVEL)");
    }

    if (!s.paths.ensureCreated()) {
        s.diagnostics.log(LogLevel::Error, "app data folder could not be created");
    }

    CoreBridgeOptions options;
    options.configPath = s.paths.settingsFile().wstring();
    options.osLocale = userLocaleName();
    s.bridge = std::make_unique<CoreBridge>(options);
    // Core decision lines reach the log from the bridge worker. Until this sink is set they stay in the core.
    s.bridge->setDiagnosticSink([diagnostics = &s.diagnostics](const std::string& line) {
        diagnostics->log(LogLevel::Notice, line);
    });
    if (!s.bridge->isOpen()) {
        s.diagnostics.log(LogLevel::Error, "core did not open; monitor and setting changes will not apply");
    }

    s.submitter = std::make_unique<BridgeSubmitter>(*s.bridge);
    s.executor = std::make_unique<ThreadExecutor>();
    // Discovery reports go to the controls driver, which is set as the listener below.
    s.ddc = std::make_unique<DdcController>(s.catalog, s.ports, *s.submitter, *s.executor, s.sleeper);
    // The controls driver owns the slider, key and draft state. It is built after ddc, and ddc
    // reports discovery to it only once start() runs, which is after this constructor.
    s.controlsApi = std::make_unique<telaviva::CoreControlsApi>();
    s.controls = std::make_unique<telaviva::ControlsDriver>(*s.controlsApi, *s.submitter, *s.ddc, *s.executor,
        s.scheduler, s.clock);
    s.ddc->setListener(s.controls.get());
    // DDC attempt and discovery lines go to the diagnostic log. Set before any traffic, like the trace below.
    s.ddc->setNotice([diagnostics = &s.diagnostics](const std::string& line) {
        diagnostics->log(LogLevel::Notice, line);
    });
    // DDC brightness recovery (ADR 0044). The callbacks run on the UI thread. The refresh-done callback comes from the
    // DDC executor, so it is queued to the UI thread through runOnUi.
    telaviva::BrightnessRecoveryController::Callbacks recovery;
    recovery.startTimer = [&s](std::chrono::milliseconds delay) { s.startRecoveryTimer(delay); };
    recovery.stopTimer = [&s] { s.stopRecoveryTimer(); };
    recovery.hasPending = [&s] { return s.ddc->hasPendingBrightnessRecovery(); };
    recovery.refresh = [&s] { s.ddc->refresh(); };
    recovery.log = [&s](const std::string& event) { s.diagnostics.log(LogLevel::Notice, event); };
    s.brightnessRecovery = std::make_unique<telaviva::BrightnessRecoveryController>(std::move(recovery));
    s.ddc->setRefreshDoneCallback([&s] {
        s.runOnUi([&s] { s.brightnessRecovery->onRefreshDone(); });
    });
    // A draft change refreshes the flyout from the latest published snapshot, as refresh() does.
    // The snapshot is copied under settingsMutex, the lock the snapshot thread writes it under.
    s.controls->setDraftObserver([&s](const std::string& monitorId, const std::string& feature) {
        // The indicator follows the volume draft of the monitor it shows. Nothing runs while it is hidden.
        if (feature == "volume") {
            s.refreshOsdVolume(monitorId);
        }
        if (!s.onFlyoutState || !s.bridge->isOpen()) {
            return;
        }
        Snapshot snapshot;
        {
            std::lock_guard<std::mutex> lock(s.settingsMutex);
            snapshot = s.latestSnapshot;
        }
        s.onFlyoutState(buildFlyoutState(snapshot, *s.controls, s.builtInProtection->isHolding(),
            s.builtInProtection->notice()));
    });
    // Trace lines reach the log only at Debug level. Otherwise the sinks stay empty and nothing is formatted.
    // Set before any traffic: nothing calls into these controllers until start() or the bridge sink below.
    if (traceDebug) {
        s.trace = [diagnostics = &s.diagnostics](const std::string& line) { diagnostics->log(LogLevel::Debug, line); };
        s.ddc->setTrace(s.trace);
    }
    s.launchAtLogin = std::make_unique<LaunchAtLogin>(s.runKey, executablePath());

    // ---- Laptop follow and ambient calibration. The probe is run only by the follower, which polls
    // only after a laptop is detected, so a desktop never reads the panel. ----
    s.uiWindow = window.hwnd();
    s.wmiPanel = std::make_unique<WmiPanel>();
    s.laptopEnvironment.panelBrightnessProbe = [panel = s.wmiPanel.get()] {
        return panel->readPercent() ? BrightnessReadability::Ok : BrightnessReadability::NotReadable;
    };
    s.laptopFollower = std::make_unique<LaptopPanelFollower>(*s.wmiPanel, s.laptopEnvironment, *s.submitter,
        s.scheduler, s.clock);
    s.adaptive = std::make_unique<AdaptiveBrightness>(s.powerSettings);
    s.autoBrightness = std::make_unique<AutoBrightnessOwner>(*s.adaptive, s.paths.autoBrightnessHoldFile(), &s.diagnostics);
    // Built-in protection dims the panel the follower reads, and reports its holding back to the follower.
    LaptopPanelFollower* follower = s.laptopFollower.get();
    s.builtInProtection = std::make_unique<BuiltInProtection>(*s.wmiPanel, *s.autoBrightness, s.scheduler, s.clock,
        s.paths.builtinProtectionSessionFile(), &s.diagnostics,
        [follower](bool holding) { follower->setHolding(holding); },
        // A notice change from the retry timer is not in a snapshot, so the flyout is rebuilt from the latest one,
        // as a draft change is. notice() is read after the lock is released, so this may call it.
        [&s] {
            // Cached for the Settings page first, which needs the change whether or not the flyout is open.
            const BuiltInNotice notice = s.builtInProtection->notice();
            {
                std::lock_guard<std::mutex> lock(s.settingsMutex);
                s.latestBuiltinNotice = notice;
            }
            if (!s.onFlyoutState || !s.bridge->isOpen()) {
                return;
            }
            Snapshot snapshot;
            {
                std::lock_guard<std::mutex> lock(s.settingsMutex);
                snapshot = s.latestSnapshot;
            }
            s.onFlyoutState(buildFlyoutState(snapshot, *s.controls, s.builtInProtection->isHolding(),
                s.builtInProtection->notice()));
        });
    s.calibrationSession = std::make_unique<CalibrationSession>(s.paths.root());
    s.calibrationPanel = std::make_unique<PanelAdapter>(*s.wmiPanel);
    s.calibrationFollow = std::make_unique<FollowPauseAdapter>(*s.laptopFollower);
    s.calibrationMonitors = std::make_unique<MonitorsAdapter>(s.settingsMutex, s.latestSnapshot, *s.controls);
    s.calibrationSettings = std::make_unique<SettingsAdapter>(s.settingsMutex, s.latestSettings, *s.bridge);
    s.calibration = std::make_unique<AmbientCalibrationController>(*s.calibrationPanel, *s.calibrationSettings,
        *s.calibrationFollow, *s.calibrationMonitors, *s.autoBrightness, *s.adaptive, *s.calibrationSession, s.scheduler);
    // Calibration is refused while built-in protection holds the screen; the controller raises the notice.
    s.calibration->setProtectionHolds([&s] { return s.builtInProtection->isHolding(); });

    // The unavailable message is handled here on the UI thread. The window keeps the handler, so it holds
    // the target weakly; shutdown() resets the target before the calibration goes.
    s.laptopTarget = std::make_shared<LaptopMessageTarget>();
    s.laptopTarget->onUnavailable = [&s] {
        if (s.calibration->isActive()) {
            s.calibration->end(CalibrationEndReason::BuiltInUnavailable);
        }
    };
    window.addHandler([weak = std::weak_ptr<LaptopMessageTarget>(s.laptopTarget)](UINT message, WPARAM,
                          LPARAM) -> std::optional<LRESULT> {
        if (message != kLaptopUnavailableMessage) {
            return std::nullopt;
        }
        const auto target = weak.lock();
        if (!target || !target->onUnavailable) {
            return std::nullopt;
        }
        target->onUnavailable();
        return LRESULT{ 0 };
    });

    // Keep awake with presence. Built here, before the session, power and screensaver callbacks below, which
    // report to it through the weak copy. The backend reads the screensaver probe, which lives in Services.
    s.keepAwakeBackend = std::make_shared<Win32KeepAwakeBackend>(s.screensaverProbe);
    s.keepAwake = std::make_shared<KeepAwakeController>(*s.keepAwakeBackend, s.scheduler, s.clock);
    const std::weak_ptr<Win32KeepAwakeBackend> keepAwakeBackendWeak = s.keepAwakeBackend;

    // The Home Assistant service submits its sensor ticks through the bridge, which outlives it: shutdown() stops it before the
    // bridge drains. Nothing connects until a snapshot carries a sensor configuration.
    {
        CoreBridge* sensorBridge = s.bridge.get();
        s.sensors = std::make_unique<SensorService>(s.scheduler, [sensorBridge](const std::string& json) {
            static_cast<void>(sensorBridge->submit(json));
        });
    }

    // The DDC controller is the only target of these callbacks, and it outlives the session object.
    DdcController* ddc = s.ddc.get();
    SessionEventCallbacks events;
    // The display going off ends a calibration: the panel and the monitor would be read while nothing is shown.
    events.onDisplayState = [this, ddc, &s, keepAwakeBackendWeak](bool displayOn) {
        s.diagnostics.log(LogLevel::Notice, displayOn ? "display_wake" : "display_sleep");
        s.diagnostics.log(LogLevel::Notice, displayOn ? "display_power on=true" : "display_power on=false");
        ddc->onDisplayState(displayOn);
        s.controls->displayPower(displayOn);
        s.laptopEnvironment.recordDisplayStatus(displayOn);
        s.laptopFollower->onDisplayStatusChanged(displayOn);
        if (!displayOn && s.calibration->isActive()) {
            s.calibration->end(CalibrationEndReason::DisplaySleep);
        }
        if (const auto backend = keepAwakeBackendWeak.lock()) {
            backend->setDisplayAsleep(!displayOn);
            reportKeepAwakeSession();
        }
    };
    events.onResume = [this, ddc, &s, keepAwakeBackendWeak] {
        s.diagnostics.log(LogLevel::Notice, "resume_refresh");
        ddc->refresh();
        // A resume restarts the brightness recovery. It runs on the UI thread, where onResume is called.
        s.runOnUi([&s] { s.brightnessRecovery->reset(); });
        if (const auto backend = keepAwakeBackendWeak.lock()) {
            backend->setSystemSleeping(false);
            reportKeepAwakeSession();
        }
        // The Home Assistant session reconnects at once after a wake. Session lock events are not routed to it, so a lock never stops it.
        s.sensors->resume();
    };
    // Runs in the suspend notification with a tight time budget, so it does nothing else.
    events.onSuspend = [this, &s, keepAwakeBackendWeak] {
        if (const auto backend = keepAwakeBackendWeak.lock()) {
            backend->setSystemSleeping(true);
            reportKeepAwakeSession();
        }
        // Only posts work to the Home Assistant executor, so the budget holds.
        s.sensors->suspend();
    };
    events.onSessionLock = [this, &s, keepAwakeBackendWeak](bool locked) {
        if (const auto backend = keepAwakeBackendWeak.lock()) {
            backend->setSessionLocked(locked ? std::optional<bool>(true) : std::optional<bool>(false));
            reportKeepAwakeSession();
        }
        // Lock on absence: this event confirms a lock the coordinator requested. It runs on the UI thread.
        if (locked && s.lockCoordinator) {
            s.lockCoordinator->onSessionLocked();
        }
    };
    // Runs on a scheduler thread. It reaches Services only through the shared UI handle: the work runs on the UI thread,
    // and only while the controller is alive.
    events.onTopologyChanged = [ui = s.ui, &s] {
        postToUi(*ui, [&s] {
            s.diagnostics.log(LogLevel::Notice, "topology_refresh");
            s.ddc->refresh();
            s.brightnessRecovery->reset();
        });
    };
    s.session = std::make_shared<SessionEvents>(s.scheduler, std::move(events));

    // The window keeps its handlers until it is destroyed, which can come after this
    // controller, so the handler holds the session object weakly.
    window.addHandler([weak = std::weak_ptr<SessionEvents>(s.session)](UINT message, WPARAM wParam,
                          LPARAM lParam) -> std::optional<LRESULT> {
        const auto session = weak.lock();
        if (!session) {
            return std::nullopt;
        }
        return session->handleMessage(message, wParam, lParam);
    });
    if (!SessionEvents::registerFor(window.hwnd())) {
        s.diagnostics.log(LogLevel::Error, "session notifications could not be registered; session events will not arrive");
    }

    // Presence pipeline. The callbacks below submit through the raw bridge pointer, which
    // stays valid because ~AppController destroys them before the bridge.
    CoreBridge* bridge = s.bridge.get();
    // Screensaver absence action (T027). The owned blank process ends on a thread-pool thread, which polls the monitor
    // through the same gate publish() uses: screensaverMutex, while accepting. The monitor is created after this, so the
    // callback tolerates it being absent.
    s.screensaverOs = std::make_unique<Win32ScreensaverOs>(static_cast<void*>(window.hwnd()), [&s] {
        std::lock_guard<std::mutex> lock(s.screensaverMutex);
        if (s.screensaverAccepting && s.screensaver) {
            s.screensaver->pollNow();
        }
    });
    s.screensaverStarter = std::make_unique<ScreensaverStarter>(s.screensaverConfig, *s.screensaverOs);
    s.screensaverComposite = std::make_unique<CompositeScreensaverProbe>(s.screensaverProbe, *s.screensaverOs);
    // Lock on absence (ADR 0041). The coordinator is thread-safe, and its result sink submits through the bridge, as
    // the keep-awake report does. It is reset in shutdown(), before the bridge drains.
    s.lockCoordinator = std::make_unique<telaviva::LockCoordinator>(s.sessionLocker, *s.screensaverStarter,
        *s.screensaverComposite, s.scheduler,
        [bridge](const std::string& json) { static_cast<void>(bridge->submit(json)); },
        [&s] {
            // Publishes the running screensaver to the core before the coordinator submits ok:true. The monitor may not
            // exist yet, and it is absent once shutdown has begun.
            std::lock_guard<std::mutex> lock(s.screensaverMutex);
            if (s.screensaverAccepting && s.screensaver) {
                s.screensaver->pollNow();
            }
        });

    // The runtime and model ship next to the executable (packaging/windows/build-app.ps1).
    // A missing file is logged, and InferenceHost is still built; it reports itself unavailable.
    const std::filesystem::path exeDir = std::filesystem::path(executablePath()).parent_path();
    const std::filesystem::path runtimePath = exeDir / L"onnxruntime.dll";
    const std::filesystem::path modelPath = exeDir / L"models" / kFaceModelFile;
    std::error_code ec;
    if (!std::filesystem::is_regular_file(runtimePath, ec)) {
        s.diagnostics.log(LogLevel::Error, "ONNX Runtime library is missing; presence inference is unavailable");
    }
    if (!std::filesystem::is_regular_file(modelPath, ec)) {
        s.diagnostics.log(LogLevel::Error,
            "RetinaFace model is missing (" + toUtf8(kFaceModelFile) + "); presence inference is unavailable");
    }
    // The core version is the installed version for the About page and the inference failure record.
    appVersion_ = telaviva::CoreBridge::coreVersion();
    if (appVersion_.empty()) {
        appVersion_ = "unknown";
    }
    s.diagnostics.log(LogLevel::Notice, "app_start version=" + appVersion_);
    AccelerationOptions acceleration;
    // The self-test frame ships next to the executable too. Absent means no frame, so acceleration stays off.
    // A present but invalid file is logged once and also means no frame.
    const std::filesystem::path selftestPath = exeDir / L"selftest-face.bgra";
    if (std::filesystem::is_regular_file(selftestPath, ec)) {
        SelftestFrameLoadResult selftest = loadSelftestFrame(selftestPath);
        if (selftest.ok()) {
            acceleration.selfTestFrame = std::move(selftest.frame);
        } else {
            s.diagnostics.log(LogLevel::Error, "self-test frame is not usable, presence inference uses CPU only: " +
                                                   selftest.error);
        }
    }
    acceleration.adapters = &s.adapters;
    acceleration.failures = &s.failures;
    acceleration.clock = &s.clock;
    acceleration.appVersion = appVersion_;
    acceleration.diagnostics = &s.diagnostics;
    s.analyzer = std::make_unique<InferenceHost>(s.inference, s.scheduler, runtimePath.wstring(),
        modelPath.wstring(), std::move(acceleration));
    // Applies the stored device before the first frame. latestSettings is the last published value, or the
    // default "auto" when nothing was published yet. Later changes come from publish().
    {
        std::string stored;
        {
            std::lock_guard<std::mutex> lock(s.settingsMutex);
            stored = s.latestSettings.inference_device;
        }
        s.applyInferenceDevice(stored);
    }
    s.camera = std::make_unique<MediaCaptureBackend>(s.clock);
    s.lifecycle = std::make_unique<CoreLifecycleApi>();
    s.driver = std::make_unique<CameraLifecycleDriver>(*s.camera, *s.analyzer, *s.submitter, *s.lifecycle,
        s.clock, s.scheduler);

    // Update check for the About page. Self-contained: it owns its HTTP client, clock and job runner.
    updateChecker_ = std::make_shared<telaviva::UpdateChecker>(
        appVersion_,
        std::make_shared<WinHttpGet>(),
        [](const std::string& installed, int status, const std::string& body) {
            return CoreBridge::evaluateUpdate(installed, status, body);
        },
        std::make_shared<SystemClock>(),
        [](std::function<void()> job) {
            static_cast<void>(winrt::Windows::System::Threading::ThreadPool::RunAsync(
                [job = std::move(job)](auto const&) { job(); }));
        });

    PowerEventCallbacks powerCallbacks;
    powerCallbacks.onPower = [bridge](std::optional<bool> onBattery) { bridge->submit(buildPower(onBattery)); };
    // The lid callback runs on the UI thread. A lid closed during calibration goes through the window
    // message, the same path the snapshot thread uses for an unavailable Laptop.
    powerCallbacks.onLid = [&s, keepAwakeBackendWeak](bool open) {
        s.laptopEnvironment.recordLidState(open);
        s.laptopFollower->onLidChanged(open);
        s.driver->setLidClosed(!open);
        if (!open && s.calibration->isActive()) {
            PostMessageW(s.uiWindow, kLaptopUnavailableMessage, 0, 0);
        }
        // Diagnostic only: a closed lid does not veto keep awake, so no report follows.
        if (const auto backend = keepAwakeBackendWeak.lock()) {
            backend->setLidClosed(!open);
        }
    };
    s.power = std::make_shared<PowerEvents>(s.powerReader, std::move(powerCallbacks));
    window.addHandler([weak = std::weak_ptr<PowerEvents>(s.power)](UINT message, WPARAM wParam,
                          LPARAM lParam) -> std::optional<LRESULT> {
        const auto power = weak.lock();
        if (!power) {
            return std::nullopt;
        }
        return power->handleMessage(message, wParam, lParam);
    });
    PowerEvents::registerFor(window.hwnd());
    // Reports the power source once at startup; later changes arrive as messages.
    s.power->publishCurrent();
    // The camera driver starts with the lid state the Laptop logic uses. Unknown counts as open.
    s.driver->setLidClosed(!s.laptopEnvironment.lidOpen().value_or(true));

    // Runs on a scheduler thread, or on the publish() thread when setEnabled publishes. An inactive, unknown or
    // unavailable state clears the notification, so the live probe in the backend decides. The monitor reads the
    // composite probe, so the blank screensaver this app started is reported too.
    s.screensaver =std::make_unique<ScreensaverMonitor>(s.scheduler, *s.screensaverComposite,
        [this, bridge, keepAwakeBackendWeak](ScreensaverState state) {
            bridge->submit(buildScreensaver(screensaverStateString(state)));
            if (const auto backend = keepAwakeBackendWeak.lock()) {
                backend->setScreensaverActive(state == ScreensaverState::Active ? std::optional<bool>(true)
                                                                                : std::nullopt);
                reportKeepAwakeSession();
            }
        });

    // ---- Efficiency mode (T101). Requested once, here on the UI thread, which is the thread the
    // flyout and Settings windows are shown on.
    s.efficiencyController = std::make_unique<EfficiencyController>(s.efficiency, GetCurrentThreadId());
    s.efficiencyController->onStartup();
    s.diagnostics.log(LogLevel::Error, s.efficiencyController->stateString());

    // ---- Volume and mute keys (T112). The hook is installed only while the setting asks for it,
    // from publish(). COM is already initialised as single-threaded on this thread (main.cpp),
    // which the endpoint adapter accepts.
    s.keyWake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (s.keyWake == nullptr) {
        s.diagnostics.log(LogLevel::Error, "volume keys: wake event could not be created; keys stay with Windows");
    }
    s.keyHook = std::make_unique<Win32KeyHook>([&s](std::string line) { s.diagnostics.log(LogLevel::Error, line); });
    s.keyHookController = std::make_unique<KeyHookController>(*s.keyHook, [&s](const KeyHookEvent& event) {
        // Hook thread: route read, latch and queue push, plus one signal for a swallowed key.
        const bool swallow = s.keyPolicy.onEvent(event);
        if (swallow) {
            SetEvent(s.keyWake);
        }
        return swallow;
    });
    s.audioEndpoints = std::make_unique<Win32AudioEndpoints>();
    s.monitorContainers = std::make_unique<PnpMonitorContainers>(
        [&s](const std::string& monitorId) { return s.monitorDevicePath(monitorId); });
    s.audioOwner = std::make_unique<AudioOwner>(*s.audioEndpoints, *s.monitorContainers,
        [&s](std::optional<std::string> owner) { s.onKeyOwnerChanged(std::move(owner)); });
    // Publishes the first owner. Later changes come from the endpoint callbacks and from publish().
    s.audioOwner->refresh();
    if (s.keyWake != nullptr) {
        s.keyConsumer = std::thread([&s] { s.runKeyConsumer(); });
    }

    // Crash recovery before the sink is added: no snapshot can enable the follower until a record
    // left by a previous run has been restored or kept. The owner goes first, since both holders use it.
    s.autoBrightness->recoverIfNeeded();
    s.builtInProtection->recoverIfNeeded();
    if (!s.calibration->recoverPending()) {
        s.diagnostics.log(LogLevel::Error, "calibration recovery failed; record kept for the next launch");
    }

    // Added last: the sink uses every part above. The keep-awake part runs after publish() returns, on the same
    // thread, so no lock of publish() is held.
    s.bridge->addSink([this, &s](const Snapshot& snapshot) {
        s.publish(snapshot);
        // The Home Assistant session takes its server and sensor settings, and its next tick, from the same snapshot.
        s.sensors->publish(snapshot.settings.sensors, snapshot.sensors.nextTickInMs);
        // A core that stays suspended re-reports the local state, as the macOS menu bar does. A camera that rests
        // because the sensor sees someone is suspended too.
        if (keepAwakeAccepting_ && snapshot.settings.keep_awake_with_presence &&
            snapshot.camera.mode == "suspended" &&
            (snapshot.camera.displayStatus == "suspended" || snapshot.camera.displayStatus == "suspended_sensor_present") &&
            keepAwakeCameraMonitoringAllowed(s.keepAwakeBackend->safetyState())) {
            reportKeepAwakeSession();
        }
        // The lease is applied under keepAwakeReportMutex_ and only while accepting, so it cannot land after shutdown.
        std::lock_guard<std::mutex> lock(keepAwakeReportMutex_);
        if (keepAwakeAccepting_) {
            const auto& kw = snapshot.keepAwake;
            s.keepAwake->update(kw.enabled, kw.requested, kw.generation, kw.observationId,
                keepAwakeRemainingMilliseconds(kw.validForMs, snapshot.decodedAtSteadySeconds,
                    s.clock.steadySeconds()));
        }
    });
    // Reports the session state once at startup, so the core's eligibility reflects reality without waiting for
    // a screensaver observer.
    reportKeepAwakeSession();
}

AppController::~AppController()
{
    // Queued calls check ui->alive first, so none of them touches this controller once it starts to go.
    services_->ui->alive->store(false);
    shutdown();

    Services& s = *services_;
    // The update check's scheduler goes before the checker it calls. shutdown() has already stopped its timer.
    s.autoUpdate.reset();
    s.updatePreferences.reset();
    // Queued DDC work may still use the bridge and the controller, and every task now
    // returns early because shutdown stopped DDC. Drain it before anything else goes.
    s.executor.reset();
    // The monitor is already disabled, and publish() no longer touches it. Its destructor
    // waits for a running tick, which may submit through the bridge, so it goes before the bridge.
    s.screensaver.reset();
    // The Laptop slider worker writes the panel, so it is stopped and waited for before the panel goes.
    s.stopBuiltinWrites();
    // Built-in protection goes first: its retry timer uses the panel, and it reports holding to the follower.
    s.builtInProtection.reset();
    // The follower runs on the UI thread, and a follower read may submit through the bridge, so it goes before
    // the bridge drains. The panel goes last, since the follower refers to it.
    s.laptopFollower.reset();
    s.wmiPanel.reset();
    // Joins the snapshot thread, which still calls ddc, controls, driver and calibration. The driver and the
    // controls must outlive this join, because publish() calls them on that thread.
    s.bridge.reset();
    // The Home Assistant session was stopped in shutdown(), and the snapshot thread that used it has now been joined.
    s.sensors.reset();
    // Keep awake goes after the join, since the snapshot thread reaches it through the sink until then. The
    // controller goes first, because it releases the request through the backend.
    s.keepAwake.reset();
    s.keepAwakeBackend.reset();
    // The calibration is reset after the join, because publish() calls its onSnapshot until the join completes.
    s.calibration.reset();
    s.calibrationSettings.reset();
    s.calibrationMonitors.reset();
    s.calibrationFollow.reset();
    s.calibrationPanel.reset();
    s.calibrationSession.reset();
    s.adaptive.reset();
    // The driver is shut down, so later snapshots do nothing. It goes before the camera and
    // analyzer it refers to, and the lifecycle last.
    s.driver.reset();
    s.camera.reset();
    s.analyzer.reset();
    s.lifecycle.reset();
    // The controls driver goes before the DDC controller it listens to, and the handle it calls
    // goes after both. All three follow the bridge, since the snapshot thread still calls them until the join.
    s.controls.reset();
    s.ddc.reset();
    s.controlsApi.reset();
    s.submitter.reset();
}

void AppController::start()
{
    Services& s = *services_;
    // A closed core never publishes a snapshot, so the flyout is told here instead.
    if (!s.bridge->isOpen() && s.onFlyoutState) {
        s.onFlyoutState(unavailableState());
    }
    s.ddc->refresh();
    // The brightness recovery arms when this refresh completes. The update check starts here and runs when due.
    s.runOnUi([&s] {
        s.brightnessRecovery->reset();
        if (!s.stopped && s.autoUpdate) {
            s.autoUpdate->start();
        }
    });
}

// Called once on the UI thread, after the constructor and before start(). The handles reach DdcController here, so the
// first enumeration already fills the map.
void AppController::setOsd(std::shared_ptr<OsdController> osd, std::shared_ptr<MonitorHandles> handles)
{
    Services& s = *services_;
    {
        std::lock_guard<std::mutex> lock(s.osdMutex);
        s.osd = std::move(osd);
    }
    s.ddc->setMonitorHandles(std::move(handles));
}

// Called once on the UI thread, before start(). It stores the queue and builds the background update check, and only
// then sets ready, so a caller on another thread that sees ready also sees the queue.
void AppController::setUiDispatcher(winrt::Microsoft::UI::Dispatching::DispatcherQueue const& dispatcher)
{
    if (!dispatcher) {
        return;
    }
    Services& s = *services_;
    s.ui->dispatcher = dispatcher;
    // Per-user values under HKCU\Software\TelaVivaOLED (ADR 0048). Not the Run key.
    s.updatePreferences = std::make_unique<telaviva::RegistryUpdatePreferences>(L"Software\\TelaVivaOLED");
    s.autoUpdate = std::make_unique<telaviva::AutoUpdateScheduler>(
        *s.updatePreferences,
        []() -> std::int64_t {
            return std::chrono::duration_cast<std::chrono::seconds>(
                std::chrono::system_clock::now().time_since_epoch()).count();
        },
        makeUpdateSchedule(dispatcher, s.ui->alive),
        [checker = updateChecker_] { checker->checkNow(); });
    s.ui->ready.store(true, std::memory_order_release);
}

telaviva::CoreBridge* AppController::bridge()
{
    return services_->bridge.get();
}

void AppController::shutdown()
{
    Services& s = *services_;
    if (s.stopped) {
        return;
    }
    s.stopped = true;
    // Keep awake stops first, so the OS request is released before the rest of teardown. The flag is cleared
    // under the report mutex, so no report or lease update reaches the controller after this.
    {
        std::lock_guard<std::mutex> lock(keepAwakeReportMutex_);
        keepAwakeAccepting_ = false;
    }
    s.keepAwake->shutdown();
    // The update check and the brightness recovery stop on the UI thread, where their timers run.
    s.stopUiTimers();
    // The Laptop slider stops before the restores below, so a late slider value cannot overwrite the restored level.
    s.stopBuiltinWrites();

    // Calibration ends first, while the bridge, DDC and the follower still run: it restores adaptive
    // brightness, the monitor and the Laptop panel, then deletes the record.
    if (s.calibration->isActive()) {
        s.calibration->end(CalibrationEndReason::AppQuit);
    }
    // The sensor point trial ends in the same window: a level the user did not save is put back while the monitor writes
    // still run. A session that the dialog already ended does nothing here.
    if (s.sensorPoint) {
        s.sensorPoint->end();
    }
    // Built-in protection restores the Laptop panel and the automatic brightness setting. It runs after the
    // calibration and before the follower stops, since its restore reports holding back to the follower.
    s.builtInProtection->restoreNow();
    // Drops the window's route to the calibration, so a message still queued does nothing.
    s.laptopTarget.reset();

    // Volume keys stop before anything else: the hook and its consumer submit through the
    // bridge and touch the audio owner, so they must be gone before the core drains.
    s.stopKeys();

    // Input stops first. The core then drains while DDC still runs, so pending restores
    // can reach the monitors. DDC stops last.
    SessionEvents::unregisterFor();
    s.session.reset();
    PowerEvents::unregisterFor();
    s.power.reset();
    // The lock on absence stops with the input that feeds it. Its timer is cancelled here, and a result still waiting
    // is dropped. This runs before the bridge drains, since the coordinator submits through the bridge.
    s.lockCoordinator.reset();
    {
        // Laptop follow stops under its gate, so publish() no longer touches the follower.
        // Disabling may publish builtin_display through the bridge, which is still open here.
        std::lock_guard<std::mutex> lock(s.laptopMutex);
        s.laptopAccepting = false;
        s.laptopFollower->setFollowEnabled(false);
    }
    {
        // Disabling publishes Unknown through the bridge, which is still open here.
        std::lock_guard<std::mutex> lock(s.screensaverMutex);
        s.screensaverAccepting = false;
        s.screensaver->setEnabled(false);
    }
    // setEnabled(false) waits for a probe read in flight, and quiesce waits for a running tick. Once both have returned,
    // no tick reads the probe, so the owned blank process watch can go. Its destructor waits for a running exit callback,
    // which now does nothing. The monitor itself is destroyed later, in ~AppController.
    s.screensaver->quiesce();
    s.screensaverOs.reset();
    // Closes the camera and cancels its timers while the core still drains.
    s.driver->shutdown();
    // The Home Assistant session closes its connections and stops before the bridge drains, because its executor submits
    // through the bridge. The snapshot thread stops using it from here on.
    s.sensors->stop();
    // The controls stop before the protection flush and the core drain: no later draft, key or DDC
    // completion reaches them. DDC stops last, below.
    s.controls->shutdown();
    // A pending protection value is written while the bridge still accepts commands.
    s.flushProtection(true);
    s.bridge->shutdown(8s);
    s.ddc->shutdown();
}

// ---- Efficiency mode (T101) ----

void AppController::onWindowVisibilityChanged(bool visible)
{
    Services& s = *services_;
    std::lock_guard<std::mutex> lock(s.efficiencyMutex);
    if (visible) {
        ++s.visibleWindows;
    } else if (s.visibleWindows > 0) {
        --s.visibleWindows;
    }
    s.efficiencyController->onWindowVisibilityChanged(s.visibleWindows);
}

void AppController::setBrightness(const std::string& monitorId, double value)
{
    services_->controls->slider(monitorId, "brightness", value);
}

void AppController::setVolume(const std::string& monitorId, double value)
{
    services_->controls->slider(monitorId, "volume", value);
}

void AppController::setMonitorProtected(const std::string& monitorId, bool protectedOn)
{
    // The full settings go out, as the Settings page does, so only protection_disabled changes.
    SettingsDraft draft = draftFromSnapshotSettings(currentSettings());
    draft.protectionDisabled = telaviva::withMonitorProtection(std::move(draft.protectionDisabled), monitorId,
        protectedOn);
    submit(buildSettingsPayload(draft));
}

void AppController::setProtectionBrightness(const std::string& monitorId, double value)
{
    // Ticks only store the value; the trailing timer submits the settings once.
    services_->queueProtectionBrightness(monitorId, value);
}

void AppController::setBuiltinBrightness(double value)
{
    Services& s = *services_;
    // Keeps only the newest value and arms one timer for the worker, so the UI thread never waits on the panel
    // (WmiPanel may take up to 2 s per write). The worker re-checks the hold and the reasons before it writes.
    std::lock_guard<std::mutex> lock(s.builtinMutex);
    if (!s.builtinAccepting) {
        return;
    }
    s.builtinPending = value;
    if (s.builtinArmed) {
        return;
    }
    s.builtinArmed = true;
    const std::chrono::milliseconds delay{ 0 };
    const TimerId timer = s.scheduler.scheduleOnce(delay, toleranceFor(delay), [&s] { s.writeBuiltinPending(); });
    if (timer == kInvalidTimerId) {
        s.builtinArmed = false;
        return;
    }
    s.builtinTimer = timer;
}

void AppController::onFlyoutHidden()
{
    services_->flushProtection(false);
}

void AppController::refresh()
{
    Services& s = *services_;
    s.ddc->refresh();
    // A popup refresh restarts the brightness recovery, as a topology change or a resume does.
    s.runOnUi([&s] { s.brightnessRecovery->reset(); });
    if (!s.onFlyoutState) {
        return;
    }
    // The core snapshot is read directly so the flyout shows current values without waiting
    // for the next accepted revision.
    if (!s.bridge->isOpen()) {
        s.onFlyoutState(unavailableState());
        return;
    }
    s.onFlyoutState(buildFlyoutState(s.bridge->snapshot(), *s.controls, s.builtInProtection->isHolding(),
        s.builtInProtection->notice()));
}

void AppController::openSettings()
{
    if (services_->onOpenSettings) {
        services_->onOpenSettings();
    }
}

void AppController::quit()
{
    if (services_->onQuit) {
        services_->onQuit();
    }
}

telaviva::SettingsSnapshot AppController::currentSettings()
{
    Services& s = *services_;
    std::lock_guard<std::mutex> lock(s.settingsMutex);
    return s.latestSettings;
}

KeysState AppController::keysState()
{
    Services& s = *services_;
    if (!currentSettings().hardware_keys_enabled) {
        return KeysState::Off;
    }
    std::lock_guard<std::mutex> lock(s.keyMutex);
    if (s.keyAccepting && s.keyHook && s.keyHook->isInstalled()) {
        return KeysState::Active;
    }
    return KeysState::Unavailable;
}

telaviva::Snapshot AppController::latestSnapshot()
{
    Services& s = *services_;
    std::lock_guard<std::mutex> lock(s.settingsMutex);
    return s.latestSnapshot;
}

std::vector<telaviva::CameraInfo> AppController::cameras()
{
    Services& s = *services_;
    std::lock_guard<std::mutex> lock(s.settingsMutex);
    return s.cameraCache;
}

void AppController::refreshCameras()
{
    Services& s = *services_;
    // Enumeration keeps no shared state, so it runs without the mutex; only the cache write locks.
    // The cache never holds two entries with one id; the first entry wins here (the backend already prefers the device name).
    std::vector<telaviva::CameraInfo> found = telaviva::dedupeCameras(s.camera->enumerate(), {});
    std::lock_guard<std::mutex> lock(s.settingsMutex);
    s.cameraCache = std::move(found);
}

int AppController::submit(const std::string& json)
{
    Services& s = *services_;
    {
        std::lock_guard<std::mutex> lock(s.settingsMutex);
        if (!s.settingsPublished) {
            // Returns -1 like a stopped controller, so the page sees the request as not accepted.
            s.diagnostics.log(LogLevel::Notice, "settings save ignored before the first snapshot");
            return -1;
        }
    }
    return s.bridge->submit(json);
}

std::optional<double> AppController::monitorBrightnessPercent(const std::string& monitorId)
{
    Services& s = *services_;
    std::lock_guard<std::mutex> lock(s.settingsMutex);
    for (const MonitorSnapshot& monitor : s.latestSnapshot.monitors) {
        if (monitor.id == monitorId) {
            const ChannelSnapshot& channel = monitor.brightness;
            if (!channel.observed && !channel.raw) {
                return std::nullopt;
            }
            return observedPercent(channel);
        }
    }
    return std::nullopt;
}

void AppController::setMonitorBrightness(const std::string& monitorId, double value)
{
    // The same path as the flyout slider, so the write is the one the popup makes.
    setBrightness(monitorId, value);
}

std::shared_ptr<telaviva::SensorPointSession> AppController::beginSensorPoint(const std::string& monitorId)
{
    Services& s = *services_;
    // A session still open from an earlier dialog ends first, so its level is put back before this one remembers the monitor.
    if (s.sensorPoint) {
        s.sensorPoint->end();
    }
    s.sensorPoint = std::make_shared<telaviva::SensorPointSession>(std::make_shared<ControllerSensorPointMonitor>(*this), monitorId);
    s.sensorPoint->begin();
    return s.sensorPoint;
}

// ---- Home Assistant sensors, for the Sensors page and the Add sensor dialog. The service keeps the token; the pages never get it back. ----

uint64_t AppController::sensorNowMs()
{
    return services_->sensors->nowMs();
}

telaviva::SensorTokenStatus AppController::sensorTokenStatus(const std::string& url)
{
    return services_->sensors->tokenStatus(url);
}

bool AppController::saveSensorToken(const std::string& url, const std::string& token)
{
    return services_->sensors->saveToken(url, token);
}

void AppController::sensorServerChanged(const telaviva::SensorServerSettings& previous, const telaviva::SensorServerSettings& updated)
{
    services_->sensors->serverChanged(previous, updated);
}

void AppController::startSensorBrowse(const std::string& url, const std::string& typedToken)
{
    services_->sensors->browseStart(url, typedToken);
}

void AppController::stopSensorBrowse()
{
    services_->sensors->browseStop();
}

void AppController::listSensorEntities(std::function<void(const telaviva::HaBrowseSnapshot&)> onResult)
{
    Services& s = *services_;
    // The executor delivers the result on its own thread; it is handed to the UI thread here. postToUi drops a result
    // that arrives after the controller starts to go.
    s.sensors->browseList([ui = s.ui, onResult = std::move(onResult)](const telaviva::HaBrowseSnapshot& snapshot) {
        postToUi(*ui, [onResult, snapshot] { onResult(snapshot); });
    });
}

telaviva::LaunchResult AppController::setLaunchAtLogin(bool enable)
{
    return services_->launchAtLogin->setEnabled(enable);
}

bool AppController::launchAtLoginEnabled()
{
    return services_->launchAtLogin->isEnabled();
}

// ---- Laptop and calibration (T117-T132, T164-T168) ----

LaptopStatus AppController::laptopStatus()
{
    Services& s = *services_;
    std::lock_guard<std::mutex> lock(s.settingsMutex);
    return s.latestLaptop;
}

std::wstring AppController::builtInNoticeText()
{
    Services& s = *services_;
    BuiltInNotice notice = BuiltInNotice::none;
    {
        std::lock_guard<std::mutex> lock(s.settingsMutex);
        notice = s.latestBuiltinNotice;
    }
    return builtInNoticeMessage(notice);
}

std::vector<CurvePointView> AppController::curvePoints(const std::string& monitorId)
{
    Services& s = *services_;
    std::lock_guard<std::mutex> lock(s.settingsMutex);
    std::vector<CurvePointView> points;
    const auto found = s.latestSettings.ambientCurves.find(monitorId);
    if (found != s.latestSettings.ambientCurves.end()) {
        for (const AmbientCurvePointSnapshot& point : found->second) {
            points.push_back(CurvePointView{ static_cast<int>(point.monitor), point.builtin });
        }
    }
    return points;
}

void AppController::beginCalibration(const std::string& monitorId, int point)
{
    Services& s = *services_;
    if (!s.laptopFollower->canCalibrate()) {
        return;
    }
    s.calibration->begin(monitorId, point);
}

CalibrationView AppController::calibrationView()
{
    Services& s = *services_;
    CalibrationView view;
    view.notice = noticeKey(s.calibration->notice());
    // A copy: the controller's optional is not held across the calls below.
    const std::optional<ActiveCalibration> active = s.calibration->active();
    if (!active) {
        return view;
    }
    view.active = true;
    view.monitorId = active->monitorId;
    view.point = active->point;
    view.sliderValue = active->sliderValue;
    const SliderRange range = s.calibration->allowedRange(active->point, active->monitorId);
    view.lower = range.lower;
    view.upper = range.upper;
    view.anchorReached = s.calibration->anchorReached(active->monitorId);
    return view;
}

void AppController::setCalibrationSlider(double value)
{
    services_->calibration->setSlider(value);
}

bool AppController::confirmCalibration()
{
    return services_->calibration->confirm();
}

bool AppController::removeCalibrationPoint(const std::string& monitorId, int point)
{
    return services_->calibration->removePoint(monitorId, point);
}

void AppController::endCalibration(CalibrationEndReason reason)
{
    services_->calibration->end(reason);
}

telaviva::UpdateChecker& AppController::updateChecker()
{
    return *updateChecker_;
}

const std::string& AppController::appVersion() const
{
    return appVersion_;
}

bool AppController::autoUpdateCheckEnabled() const
{
    const Services& s = *services_;
    // Before setUiDispatcher there is no store, and the switch reads as on.
    return s.updatePreferences ? s.updatePreferences->autoCheckEnabled() : true;
}

bool AppController::setAutoUpdateCheckEnabled(bool enabled)
{
    Services& s = *services_;
    // Before setUiDispatcher there is no store, so nothing is stored.
    if (!s.ui->ready.load(std::memory_order_acquire)) {
        return false;
    }
    // The write and the re-arm run on the UI thread, where the scheduler's timer lives. The About page calls this from
    // the UI thread, so the write's result is returned at once. Off the UI thread the work is only queued, and true
    // then means queued, not stored.
    if (!s.ui->dispatcher.HasThreadAccess()) {
        s.runOnUi([&s, enabled] { static_cast<void>(s.storeAutoUpdateSwitch(enabled)); });
        return true;
    }
    return s.storeAutoUpdateSwitch(enabled);
}

ISettingsHost* AppController::settingsHost()
{
    return this;
}

// ---- Advanced page: inference device ----

std::vector<DeviceOption> AppController::inferenceDevices()
{
    // The catalog is cheap and creates no device, so it is read each time the page is shown.
    return buildDeviceOptions(services_->adapters.adapters());
}

InferenceReport AppController::inferenceReport()
{
    Services& s = *services_;
    if (s.analyzer) {
        return s.analyzer->report();
    }
    // No analyzer yet: report the stored choice as not decided.
    InferenceReport report;
    report.requestedId = currentSettings().inference_device;
    return report;
}

// ---- Keep awake with presence ----

void AppController::reportKeepAwakeSession()
{
    Services& s = *services_;
    // Held across the core call, so the reports reach the core in the order they were decided. The core never
    // calls a sink from inside submit, so the snapshot thread cannot be waiting on this mutex from there.
    std::lock_guard<std::mutex> lock(keepAwakeReportMutex_);
    if (!keepAwakeAccepting_) {
        return;
    }
    const bool active = keepAwakeCameraMonitoringAllowed(s.keepAwakeBackend->safetyState());
    s.keepAwake->setSessionEligible(active);
    s.keepAwake->safetyDidChange();
    s.bridge->submit(buildKeepAwakeSession(active));
}

std::string AppController::keepAwakeStatus()
{
    Services& s = *services_;
    // A copy of the pointer, as the controller is only cleared in the destructor.
    const std::shared_ptr<KeepAwakeController> controller = s.keepAwake;
    if (!controller) {
        return "disabled";
    }
    return keepAwakeStatusName(controller->status());
}

}  // namespace telaviva::host
