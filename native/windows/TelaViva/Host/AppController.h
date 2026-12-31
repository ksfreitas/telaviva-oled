#pragma once
// Wires the core bridge, display catalog, DDC, the controls driver and session events,
// and feeds the flyout. Owned by App on the UI thread.
#include "pch.h"
#include "Host/FlyoutState.h"
#include "Host/SettingsHost.h"

#include <atomic>
#include <functional>
#include <memory>
#include <mutex>
#include <string>

namespace telaviva {
class CoreBridge;
class MonitorHandles;
}

namespace telaviva::host {

class OsdController;
class PlatformWindow;

class AppController final : public IFlyoutActions, public ISettingsHost {
public:
    // onFlyoutState runs on the core's snapshot thread. onOpenSettings and onQuit
    // run on the UI thread when the flyout asks for them.
    AppController(PlatformWindow& window, std::function<void(FlyoutState)> onFlyoutState,
        std::function<void()> onOpenSettings, std::function<void()> onQuit);
    ~AppController() override;

    AppController(const AppController&) = delete;
    AppController& operator=(const AppController&) = delete;

    // Runs the first monitor refresh. Call once, after the sinks are wired.
    void start();

    // Gives the on-screen indicator (volume only) and the monitor handle map to the controller. Call on the UI
    // thread once, after the constructor and before start(); the handles also go to DdcController. Until this is
    // called, the indicator code does nothing.
    void setOsd(std::shared_ptr<OsdController> osd, std::shared_ptr<MonitorHandles> handles);

    // Gives the controller the UI thread's dispatcher. Call on the UI thread once, after the constructor and before
    // start(), next to setOsd. The background update check, the DDC brightness recovery and the lock on absence run
    // their timers on this queue. Until it is called, all three stay off.
    void setUiDispatcher(winrt::Microsoft::UI::Dispatching::DispatcherQueue const& dispatcher);

    // Owned by the controller; valid until the controller is destroyed.
    telaviva::CoreBridge* bridge();

    // Idempotent. Drains the core while DDC still runs so pending restores can finish,
    // then stops DDC. Call from the UI thread.
    void shutdown();

    // Called on the UI thread each time the flyout or the Settings window shows or hides. The
    // caller reports only transitions. Drives the Efficiency mode UI exemption.
    void onWindowVisibilityChanged(bool visible);

    // Called on the UI thread when the flyout hides. Writes a protection brightness value that is
    // still waiting for its trailing timer, so the last slider position is not lost.
    void onFlyoutHidden();

    // IFlyoutActions. UI thread only.
    void setBrightness(const std::string& monitorId, double value) override;
    void setVolume(const std::string& monitorId, double value) override;
    void setMonitorProtected(const std::string& monitorId, bool protectedOn) override;
    void setProtectionBrightness(const std::string& monitorId, double value) override;
    void setBuiltinBrightness(double value) override;
    void refresh() override;
    void openSettings() override;
    void quit() override;

    // ISettingsHost. currentSettings, latestSnapshot, cameras and keysState are safe from any thread;
    // refreshCameras blocks and runs off the UI thread; the rest run on the UI thread.
    telaviva::SettingsSnapshot currentSettings() override;
    KeysState keysState() override;
    telaviva::Snapshot latestSnapshot() override;
    std::vector<telaviva::CameraInfo> cameras() override;
    void refreshCameras() override;
    int submit(const std::string& json) override;
    telaviva::LaunchResult setLaunchAtLogin(bool enable) override;
    bool launchAtLoginEnabled() override;

    // ISettingsHost, Laptop and calibration. laptopStatus and curvePoints are safe from any thread;
    // the calibration methods run on the UI thread only.
    LaptopStatus laptopStatus() override;
    std::vector<CurvePointView> curvePoints(const std::string& monitorId) override;
    void beginCalibration(const std::string& monitorId, int point) override;
    CalibrationView calibrationView() override;
    void setCalibrationSlider(double value) override;
    bool confirmCalibration() override;
    bool removeCalibrationPoint(const std::string& monitorId, int point) override;
    void endCalibration(telaviva::CalibrationEndReason reason) override;

    // ISettingsHost, About page.
    telaviva::UpdateChecker& updateChecker() override;
    const std::string& appVersion() const override;
    // ISettingsHost, automatic update check. The read is for the UI thread. The setter returns true when the value
    // was stored; from another thread the write is only queued, and true then means queued.
    bool autoUpdateCheckEnabled() const override;
    bool setAutoUpdateCheckEnabled(bool enabled) override;

    // The Settings pages reach the controller through this interface.
    ISettingsHost* settingsHost();

    // ISettingsHost, Advanced page. Run on the UI thread only.
    std::vector<DeviceOption> inferenceDevices() override;
    InferenceReport inferenceReport() override;

    // ISettingsHost, keep awake with presence. Safe from any thread.
    std::string keepAwakeStatus() override;

    // ISettingsHost, built-in notice. Safe from any thread: read from a value cached under settingsMutex.
    std::wstring builtInNoticeText() override;

    // ISettingsHost, MQTT sensors. sensorNowMs is safe from any thread; the rest run on the UI thread. The topic list
    // result reaches the callback on the UI thread.
    // The sensor point dialog reads and sets a monitor's brightness. Both run on the UI thread.
    std::optional<double> monitorBrightnessPercent(const std::string& monitorId) override;
    void setMonitorBrightness(const std::string& monitorId, double value) override;
    // Starts the monitor's trial session for the dialog. A session still open is ended first; shutdown ends the last one.
    std::shared_ptr<telaviva::SensorPointSession> beginSensorPoint(const std::string& monitorId) override;
    uint64_t sensorNowMs() override;
    telaviva::SensorPasswordStatus sensorPasswordStatus(const std::string& host, uint16_t port) override;
    bool saveSensorPassword(const std::string& host, uint16_t port, const std::string& password) override;
    void sensorServerChanged(const telaviva::SensorServerSettings& previous, const telaviva::SensorServerSettings& updated) override;
    void startSensorBrowse(const telaviva::SensorServerSettings& server) override;
    void stopSensorBrowse() override;
    void listSensorTopics(std::function<void(const telaviva::MqttBrowseSnapshot&)> onResult) override;

private:
    // Sends the keep-awake session state to the core. Callable from the UI thread, the snapshot thread and
    // scheduler threads. Runs entirely under keepAwakeReportMutex_, so a stale value cannot follow a newer one.
    // Never called while holding settingsMutex or any other AppController mutex.
    void reportKeepAwakeSession();

    struct Services;
    std::unique_ptr<Services> services_;
    // Built in the constructor from the core version. Declared after services_, so it is destroyed
    // first; it shares no state with the other services.
    std::string appVersion_;
    std::shared_ptr<telaviva::UpdateChecker> updateChecker_;
    // Cleared by shutdown() under keepAwakeReportMutex_, before the controller is shut down. Every report
    // and lease update checks it under that mutex, so none reaches the controller after shutdown.
    std::atomic<bool> keepAwakeAccepting_{ true };
    std::mutex keepAwakeReportMutex_;
};

}  // namespace telaviva::host
