#pragma once
// MQTT sensor models: the settings.sensors object the core stores, the sensor state and browse
// list read back in the snapshot, the output of the MQTT step, and the pure editing rules the
// Settings UI applies before it saves. The limits mirror specs/mqtt-sensor-sources/contracts.md
// and crates/telaviva-core/src/sensors/settings.rs. Parsing lives in JsonCodec.cpp.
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

// The MQTT session state, as the core names it in the snapshot and in the browse list.
enum class MqttConnection { Disabled, Connecting, Connected, Disconnected };

// The state of one sensor's last reading: ok, waiting (no message since this connection),
// offline (the availability topic says so) or invalid (the last message was not usable).
enum class SensorStatus { Ok, Waiting, Offline, Invalid };

// settings.sensors.server. The password is never part of the object; it lives in the credential store.
struct SensorServerSettings {
    bool enabled = false;
    std::string host;
    uint16_t port = 1883;
    std::string username;
    bool tls = false;
};

// One entry of settings.sensors.items.
struct SensorItem {
    std::string id;
    std::string name;
    SensorKind kind = SensorKind::Numeric;
    std::string topic;
    // Empty means the whole message; otherwise a JSON Pointer into it.
    std::string field;
    // Empty means no availability topic.
    std::string availabilityTopic;
    // Boolean sensors only: the text of the topic's value that means present, and the one that means absent.
    std::optional<std::string> present;
    std::optional<std::string> absent;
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
    // Monotonic milliseconds of the last message. Empty when the snapshot does not carry it.
    std::optional<uint64_t> receivedAtMs;
};

// The snapshot's top-level sensors object: the state of the configured sensors.
struct SensorStateSnapshot {
    MqttConnection connection = MqttConnection::Disabled;
    std::optional<std::string> error;
    // Milliseconds until the next sensor_tick is due, or empty when no timer is needed.
    std::optional<uint64_t> nextTickInMs;
    std::vector<SensorValueSnapshot> values;
};

// One field of a topic in the browse list.
struct MqttBrowseField {
    std::string field;
    std::string text;
    std::vector<SensorKind> kinds;
    // Offered for boolean fields only: the texts that mean present and absent.
    std::optional<std::pair<std::string, std::string>> pair;
};

struct MqttBrowseTopic {
    std::string topic;
    bool retained = false;
    std::vector<MqttBrowseField> fields;
    std::string availabilityTopic;
};

// The browse value of the MQTT step output: the topics the temporary session has seen.
struct MqttBrowseSnapshot {
    MqttConnection state = MqttConnection::Disabled;
    std::optional<std::string> error;
    bool truncated = false;
    std::vector<MqttBrowseTopic> topics;
};

enum class MqttEffectType { Open, Send, Close, SubmitCommand };

// One effect of the MQTT step. The fields that matter depend on the type; the others keep their defaults.
struct MqttEffect {
    MqttEffectType type = MqttEffectType::Open;
    // Open, send and close.
    uint64_t connection = 0;
    // Open only.
    std::string host;
    uint16_t port = 0;
    bool tls = false;
    // Send only: the packet bytes as lowercase hex.
    std::string hex;
    // Submit command only: a core command to submit as it is.
    std::string commandJson;
};

struct MqttStepResult {
    std::vector<MqttEffect> effects;
    // Absolute monotonic milliseconds of the next tick, or empty when none is needed.
    std::optional<uint64_t> nextDeadlineMs;
    // Present only after browse_list.
    std::optional<MqttBrowseSnapshot> browse;
};

// Which monitors take their brightness from a sensor, and whether presence uses it.
struct SensorUsage {
    // Empty unless brightness from sensors is enabled.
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

// Returns the name trimmed of surrounding ASCII whitespace, or nullopt when it is not 1 to 64
// characters (UTF-8 code points) or contains a control character.
std::optional<std::string> normalizeSensorName(std::string_view name);

// Server field checks for the UI. Host: 0 to 253 bytes with no ASCII whitespace or control
// character, and no "/" or "@". An empty host passes here; the UI requires one when the server is enabled.
// Port: 1 to 65535. Username: 0 to 128 bytes with no NUL.
bool isValidMqttHost(std::string_view host);
bool isValidMqttPort(int port);
bool isValidMqttUsername(std::string_view username);

}  // namespace telaviva
