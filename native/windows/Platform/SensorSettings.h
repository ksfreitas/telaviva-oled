#pragma once
// Home Assistant sensor models: the settings.sensors object the core stores, the sensor state and
// browse list read back in the snapshot, the output of the Home Assistant step, and the pure
// editing rules the Settings UI applies before it saves. The limits mirror
// specs/archived/home-assistant-sensors/contracts.md and
// crates/telaviva-core/src/sensors/settings.rs. Parsing lives in JsonCodec.cpp.
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace telaviva {

enum class SensorKind { Numeric, Boolean };

enum class PresenceSource { Camera, Sensor, CameraAndSensor };

// The Home Assistant session state, as the core names it in the snapshot and in the browse list.
enum class HaConnection { Disabled, Connecting, Connected, Disconnected };

// The state of one sensor's last reading: ok, waiting (no state received yet), offline (unavailable, missing or
// the server is gone) or invalid (the state text is not usable).
enum class SensorStatus { Ok, Waiting, Offline, Invalid };

// settings.sensors.server. The token is never part of the object; it lives in the credential store under the url.
struct SensorServerSettings {
    bool enabled = false;
    // The normalized address, such as http://homeassistant.local:8123; empty when no server is set.
    std::string url;
};

// One entry of settings.sensors.items.
struct SensorItem {
    std::string id;
    std::string name;
    SensorKind kind = SensorKind::Numeric;
    // <domain>.<object>, as Home Assistant names the entity.
    std::string entityId;
};

// One point of a curve: a sensor value and the monitor brightness it maps to.
struct SensorCurvePoint {
    double value = 0.0;
    double brightness = 0.0;
};

// One entry of settings.sensors.monitors. Curves are keyed by numeric sensor id.
struct MonitorSensorSettings {
    std::optional<std::string> sensorId;
    std::map<std::string, std::vector<SensorCurvePoint>> curves;
};

// The settings.sensors object. Keyed by monitor id where the core keys it.
struct SensorSettings {
    SensorServerSettings server;
    std::vector<SensorItem> items;
    bool brightnessEnabled = false;
    std::map<std::string, MonitorSensorSettings> monitors;
    PresenceSource presenceSource = PresenceSource::Camera;
    std::optional<std::string> presenceSensorId;
    uint32_t absenceWaitS = 5;
};

// One sensor's entry in the snapshot's top-level sensors.values.
struct SensorValueSnapshot {
    std::string id;
    SensorStatus status = SensorStatus::Waiting;
    // A number for a numeric sensor and a boolean for a boolean one, when the status is ok.
    // Both are empty otherwise.
    std::optional<double> number;
    std::optional<bool> flag;
    bool live = false;
    // Monotonic milliseconds of the last message that carried the state. Empty when the snapshot does not carry it.
    std::optional<uint64_t> receivedAtMs;
};

// The snapshot's top-level sensors object: the state of the configured sensors.
struct SensorStateSnapshot {
    HaConnection connection = HaConnection::Disabled;
    std::optional<std::string> error;
    // Milliseconds until the next sensor_tick is due, or empty when no timer is needed.
    std::optional<uint64_t> nextTickInMs;
    std::vector<SensorValueSnapshot> values;
};

// One entity of the browse list, as the add-sensor dialog shows it.
struct HaBrowseEntity {
    std::string entityId;
    std::string name;
    SensorKind kind = SensorKind::Numeric;
    std::optional<std::string> deviceClass;
    std::optional<std::string> unit;
    // The current state text, cut by the core to 64 characters.
    std::string text;
    // True for the entities the dialog shows without "Show all".
    bool relevant = false;
};

// The browse value of the Home Assistant step output: the entities the temporary session has read.
struct HaBrowseSnapshot {
    HaConnection state = HaConnection::Disabled;
    std::optional<std::string> error;
    bool truncated = false;
    std::vector<HaBrowseEntity> entities;
};

enum class HaEffectType { Open, Send, Close, SubmitCommand };

// One effect of the Home Assistant step. The fields that matter depend on the type; the others keep their defaults.
struct HaEffect {
    HaEffectType type = HaEffectType::Open;
    // Open, send and close.
    uint64_t connection = 0;
    // Open only: the ws:// or wss:// address of the WebSocket.
    std::string url;
    // Send only: one text message, as the core wrote it.
    std::string text;
    // Submit command only: a core command to submit as it is.
    std::string commandJson;
};

struct HaStepResult {
    std::vector<HaEffect> effects;
    // Absolute monotonic milliseconds of the next tick, or empty when none is needed.
    std::optional<uint64_t> nextDeadlineMs;
    // Present only after browse_list.
    std::optional<HaBrowseSnapshot> browse;
    // Present only after normalize_url: the normalized address, or empty when the core refused the text.
    std::optional<std::string> url;
};

// Which monitors and presence use a sensor, as the Settings UI shows before a removal.
struct SensorUsage {
    // Every monitor that names the sensor or keeps curve points for it, in monitor id order, whatever the brightness source.
    std::vector<std::string> monitorIds;
    bool presence = false;
};

// Returns the settings.sensors object as the core accepts it. Numeric items never carry present or
// absent, boolean items carry both when set, and absent sensor references are written as null.
// Keys are written in the core's order. A non-finite number is written as null, which the core rejects.
std::string buildSensorSettingsJson(const SensorSettings& settings);

// Adds a sensor with a new id of "s-" and eight lowercase hex digits, and returns that id.
// The name is trimmed and must pass normalizeSensorName; nullopt is returned for an invalid name,
// for a list that already holds 32 sensors, or when no free id turns up in a bounded number of draws.
// nextRandom supplies 32 random bits; when empty, std::random_device is used.
std::optional<std::string> addSensor(SensorSettings& settings, SensorItem item,
                                     const std::function<uint32_t()>& nextRandom = {});

// Renames a sensor after normalizeSensorName. Returns false, and changes nothing, for an unknown id or an invalid name.
bool renameSensor(SensorSettings& settings, const std::string& id, std::string_view name);

// Removes a sensor and everything that refers to it: its curves in every monitor, a monitor's
// sensor_id that equals it (cleared to null), and presence_sensor_id (cleared, with presence_source kept).
// Monitor entries left with no sensor and no curves are dropped.
void removeSensor(SensorSettings& settings, const std::string& id);

// Reports which monitors and presence use a sensor, as the Settings UI shows before a removal.
SensorUsage sensorUsage(const SensorSettings& settings, const std::string& sensorId);

// Returns the normalized address whose stored token must be erased when the server changes from previous to updated:
// the previous address, when it is set and differs from the updated one. Removing the server clears the address, so
// it counts as a change. Nothing is returned for an empty previous address.
std::optional<std::string> tokenToErase(const SensorServerSettings& previous, const SensorServerSettings& updated);

// Returns the name trimmed of surrounding ASCII whitespace, or nullopt when it is not 1 to 64
// characters (UTF-8 code points) or contains a control character.
std::optional<std::string> normalizeSensorName(std::string_view name);

// An entity ID is <domain>.<object>, both parts made of a-z, 0-9 and "_", at most 255 bytes.
bool isValidEntityId(std::string_view entityId);

// The sensor kind of an entity, from its domain: numeric for sensor, number and input_number; boolean for
// binary_sensor, input_boolean, person and device_tracker. nullopt for any other domain or an invalid ID.
std::optional<SensorKind> sensorKindForEntity(std::string_view entityId);

// Limits of the automatic brightness curves, as the core accepts them: points per curve, curves per monitor, and the
// brightness range of a point. The Settings UI applies them before it saves.
inline constexpr std::size_t kMaxCurvePoints = 32;
inline constexpr std::size_t kMaxCurvesPerMonitor = 16;
inline constexpr double kMinCurveBrightness = 1.0;
inline constexpr double kMaxCurveBrightness = 100.0;

// Whether a typed curve brightness is a whole percent, the only brightness a point can have: a finite number with no
// fraction. 42.5, NaN and infinity are refused, as the macOS field refuses them; the slider gives whole numbers.
bool wholePercent(double value);

// The Automatic brightness source the Settings page offers. The three choices map to two switches (contracts.md):
// ambient_follow_enabled (the Laptop screen) and sensors.brightness_enabled (the sensor).
enum class BrightnessSource { Off, LaptopScreen, Sensor };

// The source the two switches describe. The sensor switch wins; without it, the Laptop following switch decides.
BrightnessSource brightnessSourceFor(bool ambientFollowEnabled, bool sensorBrightnessEnabled);

// The switch values of a chosen source. Sensor keeps the Laptop following switch as it is, so switching back to the
// Laptop screen needs no new calibration.
struct BrightnessSwitches {
    bool ambientFollowEnabled = false;
    bool sensorBrightnessEnabled = false;
};

BrightnessSwitches brightnessSwitchesFor(BrightnessSource source, bool ambientFollowEnabled);

// The Laptop screen choice is offered when a Laptop screen is available, or when it is the current choice.
bool laptopScreenOffered(bool laptopAvailable, BrightnessSource current);

// A presence source uses the camera for camera and camera_and_sensor, and the sensor for sensor and camera_and_sensor.
bool presenceUsesCamera(PresenceSource source);
bool presenceUsesSensor(PresenceSource source);

// Sets the presence source. When the sensor takes part and the chosen boolean sensor is missing or gone, the only
// boolean sensor is chosen. With no boolean sensor, or with several, none is chosen for the user.
void choosePresenceSource(SensorSettings& settings, PresenceSource source);

// Chooses the numeric sensor of one monitor, or none. An unknown or boolean id changes nothing. The monitor keeps its
// curves, because each sensor keeps its own points. A monitor left with neither a sensor nor curves is dropped.
void setMonitorSensor(SensorSettings& settings, const std::string& monitorId, const std::optional<std::string>& sensorId);

// The points of one monitor's curve for one numeric sensor, sorted by value. Empty when there are none.
std::vector<SensorCurvePoint> sensorCurveFor(const SensorSettings& settings, const std::string& monitorId,
                                             const std::string& sensorId);

// Adds a point to one sensor's curve of a monitor, sorted by value. A point with the same value gets the new brightness.
// Returns false, and changes nothing, when the sensor is not a numeric item, the value is not finite, the brightness is
// outside 1 to 100, the curve already holds 32 points, or the monitor would hold more than 16 curves.
bool addSensorCurvePoint(SensorSettings& settings, const std::string& monitorId, const std::string& sensorId, double value,
                         double brightness);

// Whether addSensorCurvePoint would accept the same point. Changes nothing.
bool canAddSensorCurvePoint(const SensorSettings& settings, const std::string& monitorId, const std::string& sensorId,
                            double value, double brightness);

// Removes the point with this value from one sensor's curve. An emptied curve is dropped, and so is a monitor entry left
// with neither a sensor nor curves. Returns false when there is no such point.
bool removeSensorCurvePoint(SensorSettings& settings, const std::string& monitorId, const std::string& sensorId, double value);

// Replaces the point whose value is oldValue with newValue and brightness, keeping the curve sorted by value. The old point is
// matched by its stored value, exactly. Returns false, and changes nothing, when there is no point with oldValue, when another
// point already has newValue, when the sensor is not a numeric item, or when newValue or brightness is out of range.
bool replaceSensorCurvePoint(SensorSettings& settings, const std::string& monitorId, const std::string& sensorId, double oldValue,
                             double newValue, double brightness);

// Whether replaceSensorCurvePoint would accept the same change. Changes nothing.
bool canReplaceSensorCurvePoint(const SensorSettings& settings, const std::string& monitorId, const std::string& sensorId,
                                double oldValue, double newValue, double brightness);

// The sensors of one kind, in list order.
std::vector<SensorItem> sensorsOfKind(const SensorSettings& settings, SensorKind kind);

}  // namespace telaviva
