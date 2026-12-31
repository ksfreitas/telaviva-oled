#pragma once
// Texts and formatting shared by the Sensors page and the Add sensor dialog. The keys are resolved with Str()
// by the callers, so every literal key stays visible to the strings test.
#include "Platform/SensorSettings.h"

#include <cstdint>
#include <string>
#include <string_view>

namespace telaviva::host {

// The resource key of the plain sentence for a connection error code from the core, or an empty view for an
// empty or unknown code. local_network_denied is macOS only, so Windows shows the unreachable sentence for it.
std::string_view connectionErrorKey(const std::string& code);

// The resource key of the connection state: off when the server is disabled, otherwise connecting, connected
// or not connected.
std::string_view connectionStateKey(bool enabled, MqttConnection connection);

// A number without a fraction when it is whole, otherwise up to three decimals with trailing zeros removed.
std::wstring formatSensorNumber(double value);

// The live value of a sensor: its number, Present or Absent for a boolean one, or the text of its status.
std::wstring sensorValueText(const SensorValueSnapshot& value, SensorKind kind);

// "Received N s ago" or "Received N min ago" for the last message, measured against nowMs, or "Not received yet".
std::wstring receivedText(const SensorValueSnapshot& value, uint64_t nowMs);
// The same wording for a message that arrived at receivedAtMs, on the sensorNowMs clock. Used where only the arrival time is known.
std::wstring receivedAgoText(uint64_t receivedAtMs, uint64_t nowMs);

// The default name of a sensor: the last segment of its field, or of its topic when it reads the whole message.
std::string defaultSensorName(const std::string& topic, const std::string& field);

}  // namespace telaviva::host
