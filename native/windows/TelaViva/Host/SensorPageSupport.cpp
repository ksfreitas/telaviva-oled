#include "pch.h"
#include "Host/SensorPageSupport.h"

#include "Host/SettingsPageSupport.h"
#include "Host/Strings.h"

#include <cmath>
#include <iomanip>
#include <sstream>

namespace telaviva::host {

std::string_view connectionErrorKey(const std::string& code)
{
    if (code == "unreachable" || code == "local_network_denied") {
        return "sensors.error.unreachable";
    }
    if (code == "host_not_found") {
        return "sensors.error.hostNotFound";
    }
    if (code == "tls_untrusted") {
        return "sensors.error.tlsUntrusted";
    }
    if (code == "tls_failed") {
        return "sensors.error.tlsFailed";
    }
    if (code == "auth") {
        return "sensors.error.auth";
    }
    if (code == "rejected") {
        return "sensors.error.rejected";
    }
    if (code == "subscribe_denied") {
        return "sensors.error.subscribeDenied";
    }
    if (code == "protocol") {
        return "sensors.error.protocol";
    }
    if (code == "closed") {
        return "sensors.error.closed";
    }
    return {};
}

std::string_view connectionStateKey(bool enabled, MqttConnection connection)
{
    if (!enabled || connection == MqttConnection::Disabled) {
        return "sensors.state.off";
    }
    switch (connection) {
    case MqttConnection::Connecting:
        return "sensors.state.connecting";
    case MqttConnection::Connected:
        return "sensors.state.connected";
    case MqttConnection::Disconnected:
    case MqttConnection::Disabled:
        break;
    }
    return "sensors.state.disconnected";
}

std::wstring formatSensorNumber(double value)
{
    if (!std::isfinite(value)) {
        return L"";
    }
    std::wostringstream out;
    out << std::fixed << std::setprecision(3) << value;
    std::wstring text = out.str();
    if (text.find(L'.') != std::wstring::npos) {
        while (!text.empty() && text.back() == L'0') {
            text.pop_back();
        }
        if (!text.empty() && text.back() == L'.') {
            text.pop_back();
        }
    }
    if (text == L"-0") {
        text = L"0";
    }
    return text;
}

std::wstring sensorValueText(const SensorValueSnapshot& value, SensorKind kind)
{
    switch (value.status) {
    case SensorStatus::Ok:
        if (kind == SensorKind::Numeric && value.number) {
            return formatSensorNumber(*value.number);
        }
        if (kind == SensorKind::Boolean && value.flag) {
            return Str(*value.flag ? "sensors.value.present" : "sensors.value.absent");
        }
        return Str("sensors.value.waiting");
    case SensorStatus::Offline:
        return Str("sensors.value.offline");
    case SensorStatus::Invalid:
        return Str("sensors.value.invalid");
    case SensorStatus::Waiting:
        break;
    }
    return Str("sensors.value.waiting");
}

std::wstring receivedText(const SensorValueSnapshot& value, uint64_t nowMs)
{
    if (!value.receivedAtMs) {
        return Str("sensors.received.none");
    }
    return receivedAgoText(*value.receivedAtMs, nowMs);
}

std::wstring receivedAgoText(uint64_t receivedAtMs, uint64_t nowMs)
{
    const uint64_t elapsed = nowMs > receivedAtMs ? nowMs - receivedAtMs : 0;
    if (elapsed < 60000) {
        return fillPlaceholder(Str("sensors.received.seconds"), L"{0}", std::to_wstring(elapsed / 1000));
    }
    return fillPlaceholder(Str("sensors.received.minutes"), L"{0}", std::to_wstring(elapsed / 60000));
}

std::string defaultSensorName(const std::string& topic, const std::string& field)
{
    const std::string& source = field.empty() ? topic : field;
    const std::size_t slash = source.find_last_of('/');
    std::string name = slash == std::string::npos ? source : source.substr(slash + 1);
    return name.empty() ? topic : name;
}

}  // namespace telaviva::host
