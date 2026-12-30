#include "SensorSettings.h"

#include "JsonCodec.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <random>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace telaviva {
namespace {

// Mirror the limits in specs/mqtt-sensor-sources/contracts.md and sensors/settings.rs.
constexpr std::size_t kMaxItems = 32;
constexpr std::size_t kMaxNameChars = 64;
constexpr std::size_t kMaxHostBytes = 253;
constexpr std::size_t kMaxUsernameBytes = 128;
// Eight hex digits give about four billion ids, so a clash is rare; the bound stops a broken generator from looping.
constexpr int kIdAttempts = 16;
constexpr std::string_view kAsciiSpace = " \t\r\n\v\f";

uint32_t randomWord()
{
    std::random_device device;
    return device();
}

// "s-" and eight lowercase hex digits, most significant first.
std::string sensorIdFrom(uint32_t value)
{
    static constexpr char kDigits[] = "0123456789abcdef";
    std::string id = "s-";
    for (int shift = 28; shift >= 0; shift -= 4) {
        id.push_back(kDigits[(value >> shift) & 0xFu]);
    }
    return id;
}

// Counts UTF-8 code points: every byte that is not a continuation byte starts one.
std::size_t codePointCount(std::string_view text)
{
    std::size_t count = 0;
    for (const char c : text) {
        if ((static_cast<unsigned char>(c) & 0xC0u) != 0x80u) {
            ++count;
        }
    }
    return count;
}

// ASCII control characters, DEL, and the C1 controls U+0080 to U+009F (UTF-8 C2 80 to C2 9F).
bool hasControlCharacter(std::string_view text)
{
    for (std::size_t i = 0; i < text.size(); ++i) {
        const auto byte = static_cast<unsigned char>(text[i]);
        if (byte < 0x20 || byte == 0x7F) {
            return true;
        }
        if (byte == 0xC2 && i + 1 < text.size()) {
            const auto next = static_cast<unsigned char>(text[i + 1]);
            if (next >= 0x80 && next <= 0x9F) {
                return true;
            }
        }
    }
    return false;
}

SensorItem* itemWithId(SensorSettings& settings, const std::string& id)
{
    for (SensorItem& item : settings.items) {
        if (item.id == id) {
            return &item;
        }
    }
    return nullptr;
}

// Encoding helpers. Each object member is built once as "key":value text, and the parts are joined here.

std::string member(std::string_view key, const std::string& rawValue)
{
    return jsonQuote(key) + ":" + rawValue;
}

std::string joinWith(const std::vector<std::string>& parts, char open, char close)
{
    std::string out(1, open);
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (i > 0) {
            out.push_back(',');
        }
        out += parts[i];
    }
    out.push_back(close);
    return out;
}

std::string boolText(bool value)
{
    return value ? "true" : "false";
}

// Shortest round-trip form, so 12.0 is written as 12. JSON has no NaN or infinity, so those become null.
std::string numberText(double value)
{
    if (!std::isfinite(value)) {
        return "null";
    }
    char buffer[32];
    const auto result = std::to_chars(buffer, buffer + sizeof buffer, value);
    return std::string(buffer, result.ptr);
}

std::string optionalText(const std::optional<std::string>& value)
{
    return value ? jsonQuote(*value) : std::string("null");
}

const char* kindName(SensorKind kind)
{
    return kind == SensorKind::Boolean ? "boolean" : "numeric";
}

const char* presenceSourceName(PresenceSource source)
{
    if (source == PresenceSource::Sensor) {
        return "sensor";
    }
    if (source == PresenceSource::CameraAndSensor) {
        return "camera_and_sensor";
    }
    return "camera";
}

std::string serverJson(const SensorServerSettings& server)
{
    return joinWith({member("enabled", boolText(server.enabled)), member("host", jsonQuote(server.host)),
                     member("port", std::to_string(server.port)), member("username", jsonQuote(server.username)),
                     member("tls", boolText(server.tls))},
                    '{', '}');
}

std::string itemJson(const SensorItem& item)
{
    std::vector<std::string> members = {
        member("id", jsonQuote(item.id)),
        member("name", jsonQuote(item.name)),
        member("kind", jsonQuote(kindName(item.kind))),
        member("topic", jsonQuote(item.topic)),
        member("field", jsonQuote(item.field)),
        member("availability_topic", jsonQuote(item.availabilityTopic)),
    };
    // The core rejects present and absent on a numeric item, so only a boolean item carries them.
    if (item.kind == SensorKind::Boolean) {
        if (item.present) {
            members.push_back(member("present", jsonQuote(*item.present)));
        }
        if (item.absent) {
            members.push_back(member("absent", jsonQuote(*item.absent)));
        }
    }
    return joinWith(members, '{', '}');
}

std::string curveJson(const std::vector<SensorCurvePoint>& points)
{
    std::vector<std::string> parts;
    parts.reserve(points.size());
    for (const SensorCurvePoint& point : points) {
        parts.push_back(joinWith({member("value", numberText(point.value)),
                                  member("brightness", numberText(point.brightness))},
                                 '{', '}'));
    }
    return joinWith(parts, '[', ']');
}

std::string monitorJson(const MonitorSensorSettings& monitor)
{
    std::vector<std::string> curves;
    for (const auto& [sensorId, points] : monitor.curves) {
        curves.push_back(member(sensorId, curveJson(points)));
    }
    return joinWith({member("sensor_id", optionalText(monitor.sensorId)),
                     member("curves", joinWith(curves, '{', '}'))},
                    '{', '}');
}

}  // namespace

std::string buildSensorSettingsJson(const SensorSettings& settings)
{
    std::vector<std::string> items;
    items.reserve(settings.items.size());
    for (const SensorItem& item : settings.items) {
        items.push_back(itemJson(item));
    }
    std::vector<std::string> monitors;
    for (const auto& [monitorId, monitor] : settings.monitors) {
        monitors.push_back(member(monitorId, monitorJson(monitor)));
    }
    return joinWith({member("server", serverJson(settings.server)),
                     member("items", joinWith(items, '[', ']')),
                     member("brightness_enabled", boolText(settings.brightnessEnabled)),
                     member("monitors", joinWith(monitors, '{', '}')),
                     member("presence_source", jsonQuote(presenceSourceName(settings.presenceSource))),
                     member("presence_sensor_id", optionalText(settings.presenceSensorId)),
                     member("absence_wait_s", std::to_string(settings.absenceWaitS))},
                    '{', '}');
}

std::optional<std::string> normalizeSensorName(std::string_view name)
{
    const std::size_t first = name.find_first_not_of(kAsciiSpace);
    if (first == std::string_view::npos) {
        return std::nullopt;
    }
    const std::size_t last = name.find_last_not_of(kAsciiSpace);
    const std::string_view trimmed = name.substr(first, last - first + 1);
    if (codePointCount(trimmed) > kMaxNameChars || hasControlCharacter(trimmed)) {
        return std::nullopt;
    }
    return std::string(trimmed);
}

std::optional<std::string> addSensor(SensorSettings& settings, SensorItem item, const std::function<uint32_t()>& nextRandom)
{
    if (settings.items.size() >= kMaxItems) {
        return std::nullopt;
    }
    const std::optional<std::string> name = normalizeSensorName(item.name);
    if (!name) {
        return std::nullopt;
    }
    for (int attempt = 0; attempt < kIdAttempts; ++attempt) {
        const std::string id = sensorIdFrom(nextRandom ? nextRandom() : randomWord());
        const bool taken = std::any_of(settings.items.begin(), settings.items.end(),
                                       [&id](const SensorItem& existing) { return existing.id == id; });
        if (!taken) {
            item.id = id;
            item.name = *name;
            settings.items.push_back(std::move(item));
            return id;
        }
    }
    return std::nullopt;
}

bool renameSensor(SensorSettings& settings, const std::string& id, std::string_view name)
{
    SensorItem* item = itemWithId(settings, id);
    const std::optional<std::string> normalized = normalizeSensorName(name);
    if (item == nullptr || !normalized) {
        return false;
    }
    item->name = *normalized;
    return true;
}

void removeSensor(SensorSettings& settings, const std::string& id)
{
    settings.items.erase(std::remove_if(settings.items.begin(), settings.items.end(),
                                        [&id](const SensorItem& item) { return item.id == id; }),
                         settings.items.end());

    for (auto it = settings.monitors.begin(); it != settings.monitors.end();) {
        MonitorSensorSettings& monitor = it->second;
        monitor.curves.erase(id);
        if (monitor.sensorId && *monitor.sensorId == id) {
            monitor.sensorId.reset();
        }
        if (!monitor.sensorId && monitor.curves.empty()) {
            it = settings.monitors.erase(it);
        } else {
            ++it;
        }
    }

    // The presence source stays as it is; only the sensor reference goes.
    if (settings.presenceSensorId && *settings.presenceSensorId == id) {
        settings.presenceSensorId.reset();
    }
}

SensorUsage sensorUsage(const SensorSettings& settings, const std::string& sensorId)
{
    SensorUsage usage;
    if (settings.brightnessEnabled) {
        for (const auto& [monitorId, monitor] : settings.monitors) {
            if (monitor.sensorId && *monitor.sensorId == sensorId) {
                usage.monitorIds.push_back(monitorId);
            }
        }
    }
    usage.presence = settings.presenceSource != PresenceSource::Camera && settings.presenceSensorId &&
                     *settings.presenceSensorId == sensorId;
    return usage;
}

bool isValidMqttHost(std::string_view host)
{
    if (host.size() > kMaxHostBytes) {
        return false;
    }
    for (const char c : host) {
        const auto byte = static_cast<unsigned char>(c);
        if (byte <= 0x20 || byte == 0x7F || c == '/' || c == '@') {
            return false;
        }
    }
    return true;
}

bool isValidMqttPort(int port)
{
    return port >= 1 && port <= 65535;
}

bool isValidMqttUsername(std::string_view username)
{
    return username.size() <= kMaxUsernameBytes && username.find('\0') == std::string_view::npos;
}

}  // namespace telaviva
