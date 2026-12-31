#pragma once
// The trial brightness of the sensor point dialog's "use the current light" mode. Opening the session starts the sensor
// calibration of a monitor and remembers its brightness; the dialog moves the monitor while it runs. Saving keeps the level
// the monitor has; any other end restores the remembered level. The session ends once, so the dialog and the app's shutdown
// can both end it. The class is UI-free: the shell supplies the monitor through ISensorPointMonitor.
#include <memory>
#include <optional>
#include <string>

namespace telaviva {

// The monitor side of a session. The controller implements it on the UI thread, through the same paths as the flyout slider
// and the core submit.
class ISensorPointMonitor {
public:
    virtual ~ISensorPointMonitor() = default;

    // The monitor's observed brightness in percent, or nullopt when it cannot be read.
    virtual std::optional<double> brightnessPercent(const std::string& monitorId) = 0;
    // Moves the monitor's brightness, as the flyout slider does.
    virtual void setBrightness(const std::string& monitorId, double percent) = 0;
    // Sends one update_settings command (a sensor calibration command) to the core.
    virtual void submit(const std::string& json) = 0;
};

class SensorPointSession {
public:
    SensorPointSession(std::shared_ptr<ISensorPointMonitor> monitor, std::string monitorId);

    // Remembers the monitor's brightness and starts the sensor calibration of the monitor. Does nothing once begun.
    void begin();
    // Moves the monitor while the session is active. Does nothing otherwise.
    void setLevel(double percent);
    // Marks the level the monitor has as kept (Save): end() then restores nothing.
    void keepLevel();
    // Ends an active session once. Unless keepLevel was called, the remembered brightness is restored first, then the sensor
    // calibration ends. A second end, or an end before begin, does nothing.
    void end();

    bool active() const { return phase_ == Phase::Active; }
    // The brightness begin remembered, or nullopt when it could not be read.
    std::optional<double> remembered() const { return remembered_; }

private:
    enum class Phase { Idle, Active, Ended };

    std::shared_ptr<ISensorPointMonitor> monitor_;
    std::string monitorId_;
    Phase phase_ = Phase::Idle;
    std::optional<double> remembered_;
    bool kept_ = false;
};

}  // namespace telaviva
