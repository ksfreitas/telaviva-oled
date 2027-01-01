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

// Mirror the limits in specs/archived/mqtt-sensor-sources/contracts.md and sensors/settings.rs.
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
    // The brightness source is not checked: a monitor that names the sensor or keeps points for it is a user of it
    // even when the source is elsewhere, so removing the sensor still asks first and still clears those references.
    for (const auto& [monitorId, monitor] : settings.monitors) {
        const auto curve = monitor.curves.find(sensorId);
        const bool hasPoints = curve != monitor.curves.end() && !curve->second.empty();
        if ((monitor.sensorId && *monitor.sensorId == sensorId) || hasPoints) {
            usage.monitorIds.push_back(monitorId);
        }
    }
    usage.presence = settings.presenceSource != PresenceSource::Camera && settings.presenceSensorId &&
                     *settings.presenceSensorId == sensorId;
    return usage;
}

std::vector<SensorPasswordKey> passwordKeysToErase(const SensorServerSettings& previous, const SensorServerSettings& updated)
{
    if (previous.host.empty()) {
        return {};
    }
    if (previous.host == updated.host && previous.port == updated.port) {
        return {};
    }
    return { SensorPasswordKey{ previous.host, previous.port } };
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

bool isValidSensorTopic(std::string_view topic)
{
    return !topic.empty() && topic.size() <= 256 && topic.find_first_of("#+") == std::string_view::npos &&
           topic.find('\0') == std::string_view::npos;
}

bool isValidSensorField(std::string_view field)
{
    if (field.empty()) {
        return true;
    }
    return field.size() <= 256 && field.front() == '/' && field.find('\0') == std::string_view::npos;
}

bool isValidBooleanPair(std::string_view present, std::string_view absent)
{
    const std::size_t presentLength = codePointCount(present);
    const std::size_t absentLength = codePointCount(absent);
    if (presentLength == 0 || presentLength > 64 || absentLength == 0 || absentLength > 64) {
        return false;
    }
    // Compared byte by byte with ASCII letters folded; non-ASCII bytes are compared as they are.
    const auto fold = [](char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; };
    if (present.size() != absent.size()) {
        return true;
    }
    for (std::size_t i = 0; i < present.size(); ++i) {
        if (fold(present[i]) != fold(absent[i])) {
            return true;
        }
    }
    return false;
}

namespace {

// True when the id names an item of the given kind.
bool isSensorOfKind(const SensorSettings& settings, const std::string& id, SensorKind kind)
{
    return std::any_of(settings.items.begin(), settings.items.end(),
                       [&id, kind](const SensorItem& item) { return item.id == id && item.kind == kind; });
}

// Points keep their value as the key: a value that is already on the curve only takes the new brightness.
std::vector<SensorCurvePoint>::iterator findPointWithValue(std::vector<SensorCurvePoint>& points, double value)
{
    return std::find_if(points.begin(), points.end(),
                        [value](const SensorCurvePoint& point) { return point.value == value; });
}

bool isCurveBrightness(double brightness)
{
    return std::isfinite(brightness) && brightness >= kMinCurveBrightness && brightness <= kMaxCurveBrightness;
}

}  // namespace

BrightnessSource brightnessSourceFor(bool ambientFollowEnabled, bool sensorBrightnessEnabled)
{
    if (sensorBrightnessEnabled) {
        return BrightnessSource::Sensor;
    }
    return ambientFollowEnabled ? BrightnessSource::LaptopScreen : BrightnessSource::Off;
}

BrightnessSwitches brightnessSwitchesFor(BrightnessSource source, bool ambientFollowEnabled)
{
    switch (source) {
    case BrightnessSource::Off:
        return BrightnessSwitches{ false, false };
    case BrightnessSource::LaptopScreen:
        return BrightnessSwitches{ true, false };
    case BrightnessSource::Sensor:
        // The Laptop following switch is not changed, so it remembers the previous source.
        return BrightnessSwitches{ ambientFollowEnabled, true };
    }
    return BrightnessSwitches{ ambientFollowEnabled, false };
}

bool laptopScreenOffered(bool laptopAvailable, BrightnessSource current)
{
    return laptopAvailable || current == BrightnessSource::LaptopScreen;
}

bool presenceUsesCamera(PresenceSource source)
{
    return source != PresenceSource::Sensor;
}

bool presenceUsesSensor(PresenceSource source)
{
    return source != PresenceSource::Camera;
}

void choosePresenceSource(SensorSettings& settings, PresenceSource source)
{
    settings.presenceSource = source;
    if (!presenceUsesSensor(source)) {
        return;
    }
    if (settings.presenceSensorId && isSensorOfKind(settings, *settings.presenceSensorId, SensorKind::Boolean)) {
        return;
    }
    const std::vector<SensorItem> booleans = sensorsOfKind(settings, SensorKind::Boolean);
    settings.presenceSensorId = booleans.size() == 1 ? std::optional<std::string>(booleans.front().id) : std::nullopt;
}

void setMonitorSensor(SensorSettings& settings, const std::string& monitorId, const std::optional<std::string>& sensorId)
{
    if (sensorId && !isSensorOfKind(settings, *sensorId, SensorKind::Numeric)) {
        return;
    }
    const auto found = settings.monitors.find(monitorId);
    if (found == settings.monitors.end()) {
        if (sensorId) {
            settings.monitors[monitorId].sensorId = sensorId;
        }
        return;
    }
    found->second.sensorId = sensorId;
    if (!found->second.sensorId && found->second.curves.empty()) {
        settings.monitors.erase(found);
    }
}

std::vector<SensorCurvePoint> sensorCurveFor(const SensorSettings& settings, const std::string& monitorId,
                                             const std::string& sensorId)
{
    const auto monitor = settings.monitors.find(monitorId);
    if (monitor == settings.monitors.end()) {
        return {};
    }
    const auto curve = monitor->second.curves.find(sensorId);
    if (curve == monitor->second.curves.end()) {
        return {};
    }
    std::vector<SensorCurvePoint> points = curve->second;
    std::sort(points.begin(), points.end(),
              [](const SensorCurvePoint& a, const SensorCurvePoint& b) { return a.value < b.value; });
    return points;
}

bool addSensorCurvePoint(SensorSettings& settings, const std::string& monitorId, const std::string& sensorId, double value,
                         double brightness)
{
    // Every check runs before anything changes, so a refused point leaves no empty entry behind.
    if (!isSensorOfKind(settings, sensorId, SensorKind::Numeric) || !std::isfinite(value) || !isCurveBrightness(brightness)) {
        return false;
    }
    const auto found = settings.monitors.find(monitorId);
    const std::vector<SensorCurvePoint>* curve = nullptr;
    std::size_t curveCount = 0;
    if (found != settings.monitors.end()) {
        curveCount = found->second.curves.size();
        const auto existingCurve = found->second.curves.find(sensorId);
        if (existingCurve != found->second.curves.end()) {
            curve = &existingCurve->second;
        }
    }
    if (curve == nullptr) {
        // A new curve for this sensor counts against the monitor's curve limit.
        if (curveCount >= kMaxCurvesPerMonitor) {
            return false;
        }
    } else {
        // A new value counts against the point limit; a value already on the curve only changes its brightness.
        const bool replaces = std::any_of(curve->begin(), curve->end(),
                                          [value](const SensorCurvePoint& point) { return point.value == value; });
        if (!replaces && curve->size() >= kMaxCurvePoints) {
            return false;
        }
    }

    std::vector<SensorCurvePoint>& points = settings.monitors[monitorId].curves[sensorId];
    const auto existing = findPointWithValue(points, value);
    if (existing != points.end()) {
        existing->brightness = brightness;
        return true;
    }
    const auto at = std::upper_bound(points.begin(), points.end(), value,
                                     [](double v, const SensorCurvePoint& point) { return v < point.value; });
    points.insert(at, SensorCurvePoint{ value, brightness });
    return true;
}

bool canAddSensorCurvePoint(const SensorSettings& settings, const std::string& monitorId, const std::string& sensorId,
                            double value, double brightness)
{
    SensorSettings copy = settings;
    return addSensorCurvePoint(copy, monitorId, sensorId, value, brightness);
}

bool removeSensorCurvePoint(SensorSettings& settings, const std::string& monitorId, const std::string& sensorId, double value)
{
    const auto monitorIt = settings.monitors.find(monitorId);
    if (monitorIt == settings.monitors.end()) {
        return false;
    }
    MonitorSensorSettings& monitor = monitorIt->second;
    const auto curveIt = monitor.curves.find(sensorId);
    if (curveIt == monitor.curves.end()) {
        return false;
    }
    std::vector<SensorCurvePoint>& points = curveIt->second;
    const auto point = findPointWithValue(points, value);
    if (point == points.end()) {
        return false;
    }
    points.erase(point);
    if (points.empty()) {
        monitor.curves.erase(curveIt);
    }
    if (!monitor.sensorId && monitor.curves.empty()) {
        settings.monitors.erase(monitorIt);
    }
    return true;
}

bool replaceSensorCurvePoint(SensorSettings& settings, const std::string& monitorId, const std::string& sensorId, double oldValue,
                             double newValue, double brightness)
{
    // Every check runs before anything changes, so a refused change leaves the curve as it was.
    if (!isSensorOfKind(settings, sensorId, SensorKind::Numeric) || !std::isfinite(newValue) || !isCurveBrightness(brightness)) {
        return false;
    }
    const auto monitorIt = settings.monitors.find(monitorId);
    if (monitorIt == settings.monitors.end()) {
        return false;
    }
    const auto curveIt = monitorIt->second.curves.find(sensorId);
    if (curveIt == monitorIt->second.curves.end()) {
        return false;
    }
    std::vector<SensorCurvePoint>& points = curveIt->second;
    const auto old = findPointWithValue(points, oldValue);
    if (old == points.end()) {
        return false;
    }
    // A value already on the curve, other than the point being replaced, would be a second point with the same value.
    if (newValue != oldValue && findPointWithValue(points, newValue) != points.end()) {
        return false;
    }
    points.erase(old);
    const auto at = std::upper_bound(points.begin(), points.end(), newValue,
                                     [](double v, const SensorCurvePoint& point) { return v < point.value; });
    points.insert(at, SensorCurvePoint{ newValue, brightness });
    return true;
}

bool canReplaceSensorCurvePoint(const SensorSettings& settings, const std::string& monitorId, const std::string& sensorId,
                                double oldValue, double newValue, double brightness)
{
    SensorSettings copy = settings;
    return replaceSensorCurvePoint(copy, monitorId, sensorId, oldValue, newValue, brightness);
}

std::vector<SensorItem> sensorsOfKind(const SensorSettings& settings, SensorKind kind)
{
    std::vector<SensorItem> items;
    for (const SensorItem& item : settings.items) {
        if (item.kind == kind) {
            items.push_back(item);
        }
    }
    return items;
}

}  // namespace telaviva
