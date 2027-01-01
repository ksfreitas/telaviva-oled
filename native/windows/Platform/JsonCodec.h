#pragma once
// JSON commands sent to the core and the snapshot read back from it. Builders
// return compact UTF-8 text; the parser throws std::invalid_argument on bad input.
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "CameraSensor.h"
#include "ControlsTypes.h"
#include "SensorSettings.h"

namespace telaviva {

struct MonitorInfo {
    struct Channel {
        bool supported = false;
        std::optional<double> raw;
        std::optional<double> max;
    };

    std::string id;
    std::string name;
    bool identityStable = false;
    std::string connectionPath;
    // True for the display Windows marks as primary (MONITORINFOF_PRIMARY).
    bool primary = false;
    Channel brightness;
    Channel volume;
};

// One calibration point as the core sends it: monitor percent and the matching built-in percent.
struct AmbientCurvePointSnapshot {
    double monitor = 0.0;
    double builtin = 0.0;
};

// Keyed by monitor id; points keep the order the core sent.
using AmbientCurvesSnapshot = std::map<std::string, std::vector<AmbientCurvePointSnapshot>>;

struct SettingsSnapshot {
    bool presence_protection_enabled = false;
    bool hardware_keys_enabled = false;
    bool osd_brightness_enabled = true;
    bool osd_volume_enabled = false;
    bool ambient_follow_enabled = false;
    std::string locale;
    double presence_sampling_interval_s = 0.0;
    int volume_key_step = 0;
    std::optional<std::string> selected_camera_id;
    // Fields the Settings UI edits. The defaults match the core for a snapshot that omits them.
    double return_sampling_interval_s = 0.5;
    bool suspend_presence_on_battery = true;
    double presence_min_brightness_percent = 20.0;
    bool always_on_camera = false;
    bool screensaver_protection_enabled = false;
    bool keep_awake_with_presence = false;
    bool launch_at_login = false;
    int brightness_key_step = 5;
    std::map<std::string, double> screensaver_targets;
    std::set<std::string> protection_disabled;
    // Inference device selector: auto, cpu, ane, gpu or gpu:vvvv:dddd:n.
    std::string inference_device = "auto";
    AmbientCurvesSnapshot ambientCurves;
    bool builtin_auto_brightness_off_on_protection = false;
    std::optional<std::string> monitored_display_id;
    // Read-only: the core owns the history and rejects writes to it.
    std::vector<std::string> camera_history;
    // Keyed by display id (a monitor id or "builtin"), as screensaver_targets is.
    std::map<std::string, double> presence_min_brightness_by_display;
    // Lock on absence. The defaults match the core for a snapshot that omits them.
    bool lock_on_absence = false;
    double lock_delay_s = 5.0;
    // Action taken after a confirmed absence: lock or screensaver. The default matches the core for a snapshot that omits it.
    std::string absence_action = "lock";
    // Infrared presence detection. The default matches the core for a snapshot that omits it.
    bool infrared_presence = true;
    // Minimum face confidence in percent. The default matches the core for a snapshot that omits it.
    double face_confidence_percent = 50.0;
    // Home Assistant sensor configuration, settings.sensors. The defaults match the core for a snapshot that omits it.
    SensorSettings sensors;
};

struct ChannelSnapshot {
    bool supported = false;
    std::optional<double> observed;
    std::optional<double> raw;
    std::optional<double> desired;
    double min = 0.0;
    double max = 0.0;
    std::string status;
    // Normalized percentage 0 to 100, null when unknown. Controls events use it; observed stays raw.
    std::optional<double> normalized;
};

struct MonitorSnapshot {
    std::string id;
    std::string name;
    std::string identityStatus;
    std::string connectionPath;
    uint64_t generation = 0;
    std::string displayState;
    std::string follow;
    // What sets the brightness now: none, laptop or sensor (follow_active), and the sensor's follow state (sensor_follow).
    // The defaults match the core for a snapshot that omits them.
    std::string followActive = "none";
    std::string sensorFollow = "off";
    bool protected_ = false;
    ChannelSnapshot brightness;
    ChannelSnapshot volume;
};

struct PendingAction {
    uint64_t id = 0;
    std::string monitorId;
    uint64_t generation = 0;
    std::string kind;
    std::optional<double> value;
    std::optional<double> target;
};

struct AmbientSnapshot {
    bool enabled = false;
    bool available = false;
    bool active = false;
    bool calibrating = false;
    std::optional<double> builtinPercent;
};

// The snapshot object builtin_protection. Defaults are the inert state for a shell that never reports protectable.
struct BuiltinProtectionSnapshot {
    bool protectable = false;
    bool protected_ = false;
    bool available = false;
    std::vector<std::string> reasons;
    std::optional<double> targetPercent;
    bool holdAutoBrightness = false;
    bool holding = false;
};

// The snapshot object monitored_display: the resolved display, and whether the history is empty.
struct MonitoredDisplaySnapshot {
    std::optional<std::string> id;
    bool automatic = false;
};

// The snapshot object presence: which source decides presence, and what it says now. The defaults match the core for a
// snapshot that omits it.
struct PresenceSnapshot {
    PresenceSource source = PresenceSource::Camera;
    // present, absent, waiting (absence not confirmed yet), unknown or off.
    std::string state = "unknown";
    // camera, sensor or both; empty when the core sends null.
    std::string by;
    // Empty when the core sends null; otherwise no_sensor, server_disconnected, sensor_offline, sensor_waiting or sensor_invalid.
    std::string problem;
};

struct CameraSnapshot {
    std::string mode;
    std::string captureMode;
    std::string status;
    std::string displayStatus;
    std::optional<double> nextSampleInMs;
    std::optional<double> retryInMs;
    uint64_t generation = 0;
    std::optional<std::string> presence;
    // Sensor the shell opens for the next sample; color unless infrared is in use.
    CameraSensor sensor = CameraSensor::Color;
    // Sensor of the accepted observation behind presence; empty when presence is null or insufficient_light.
    std::optional<std::string> presenceSensor;
    // The shell reported a paired infrared source for the selected camera.
    bool infraredAvailable = false;
    // The infrared status from the core: off, none, ready, active, or the last infrared failure.
    std::string infraredStatus = "none";
    // Face confidence the core reports for the camera; empty unless the snapshot sends a number.
    std::optional<double> faceConfidence;
};

struct PowerSnapshot {
    std::optional<bool> onBattery;
};

struct ScreensaverSnapshot {
    std::string state;
};

// The snapshot object keep_awake. Defaults are the inert state for a snapshot that omits it.
struct KeepAwakeSnapshot {
    bool enabled = false;
    bool requested = false;
    uint64_t observationId = 0;
    uint64_t generation = 0;
    uint64_t validForMs = 0;
    std::string reason;
};

// The snapshot object lock. Defaults are the inert state for a snapshot that omits it.
struct LockSnapshot {
    // Mirrors settings.lock_on_absence.
    bool enabled = false;
    // The action taken after a confirmed absence: lock or screensaver. A missing field means lock.
    std::string action = "lock";
    // idle, armed, requested, locked or failed; idle when the option is off.
    std::string stage = "idle";
    // True only in stage requested: the shell must lock the session now.
    bool requested = false;
    // Unique per request. Null outside the stages requested, locked and failed, and for a negative or non-finite value.
    std::optional<uint64_t> token;
};

struct Snapshot {
    uint64_t revision = 0;
    std::string status;
    SettingsSnapshot settings;
    std::vector<MonitorSnapshot> monitors;
    std::vector<PendingAction> pendingActions;
    AmbientSnapshot ambient;
    BuiltinProtectionSnapshot builtinProtection;
    MonitoredDisplaySnapshot monitoredDisplay;
    CameraSnapshot camera;
    PowerSnapshot power;
    ScreensaverSnapshot screensaver;
    KeepAwakeSnapshot keepAwake;
    LockSnapshot lock;
    // The snapshot's top-level sensors object: the state of the configured Home Assistant sensors.
    SensorStateSnapshot sensors;
    // The snapshot's top-level presence object: the presence source, its state and any sensor problem.
    PresenceSnapshot presence;
    // Steady-clock seconds when parseSnapshot read this snapshot; keep-awake windows count down from it.
    double decodedAtSteadySeconds = 0.0;
};

// Returns text as a quoted, escaped JSON string literal.
std::string jsonQuote(std::string_view text);

std::string buildMonitorDiscovered(const MonitorInfo& monitor);
std::string buildMonitorDisconnected(const std::string& monitorId);
std::string buildMonitorDisplayState(const std::string& monitorId, uint64_t generation, const std::string& state);
std::string buildPower(std::optional<bool> onBattery);
std::string buildScreensaver(const std::string& state);
std::string buildKeepAwakeSession(bool active);
// Color is the default and adds no sensor key; Infrared adds "sensor":"infrared".
// A confidence is written only with a value, and only for present and absent observations.
std::string buildPresenceObservation(const std::string& status, uint64_t capturedAtMs, uint64_t cameraGeneration,
                                     const std::optional<std::string>& cameraStatus,
                                     CameraSensor sensor = CameraSensor::Color,
                                     std::optional<double> confidence = std::nullopt);
// Reports the state of the infrared sensor. It is never a presence observation.
std::string buildInfraredStatus(const std::string& status, uint64_t capturedAtMs, uint64_t cameraGeneration);
std::string buildCameraStatus(const std::string& status, std::optional<uint64_t> generation);
// protectable and holding default to false, which is what the legacy three-argument call sends.
std::string buildBuiltinDisplay(bool available, std::optional<double> brightness, bool calibrating,
                                bool protectable = false, bool holding = false);
// The sensor_calibration command: while active, the sensor does not move that monitor; false resumes following.
std::string buildSensorCalibration(const std::string& monitorId, bool active);
std::string buildSetBrightness(const std::string& monitorId, double value,
                               std::optional<uint64_t> connectionGeneration);
std::string buildSetVolume(const std::string& monitorId, double value, std::optional<uint64_t> connectionGeneration);
std::string buildHardwareResult(uint64_t actionId, uint64_t generation, bool ok, std::optional<double> value,
                                const std::optional<std::string>& error);
// The error code is sent only when set; the shell sets it only on failure.
std::string buildLockResult(uint64_t token, bool ok, const std::optional<std::string>& error);
// settingsJson must already be a JSON object; it is embedded unchanged.
std::string buildUpdateSettings(const std::string& settingsJson);

// Controls events for TvControls. Each returns one event object whose first number member is "now".
std::string buildControlsConfigure(double now, double brightnessStep, double volumeStep, bool keysEnabled,
                                   const std::optional<std::optional<std::string>>& volumeOwner);
std::string buildControlsObserve(double now, const Snapshot& snapshot);
std::string buildControlsSlider(double now, const std::string& monitorId, const std::string& feature, double value);
std::string buildControlsKey(double now, const std::string& key, bool down, bool repeat, bool fine,
                             const std::optional<KeyOwnerRef>& owner);
std::string buildControlsQueryDraft(double now, const std::string& monitorId, const std::string& feature);
std::string buildControlsMonitorProfile(double now, const std::string& monitorId, const std::string& manufacturer);
std::string buildControlsMonitorRemoved(double now, const std::string& monitorId);
std::string buildControlsDisplayPower(double now, bool on);
std::string buildControlsSubmitted(double now, uint64_t token, bool accepted);
std::string buildControlsAttemptDone(double now, uint64_t token, bool ok, const std::string& error,
                                     std::optional<double> value);
std::string buildControlsTick(double now);
std::string buildControlsShutdown(double now);

// Throws std::invalid_argument on malformed JSON, a non-object root, unknown effect types,
// or missing or mistyped fields.
Snapshot parseSnapshot(const std::string& json);
ControlsResult parseControlsResult(const std::string& json);
// Throws std::invalid_argument on malformed JSON, a non-object root, an effect that is not an object,
// or an effect without a known type. Missing keys read as defaults.
HaStepResult parseHaStepResult(const std::string& json);

// Milliseconds left in a keep-awake window of validForMs that was read at decodedAtSteadySeconds.
// Zero when validForMs is zero or the window has run out; a clock that moved backwards counts as no elapsed time.
uint64_t keepAwakeRemainingMilliseconds(uint64_t validForMs, double decodedAtSteadySeconds, double nowSteadySeconds);

}  // namespace telaviva
