#pragma once
// Turns the camera part of a snapshot into the resource keys and status kinds the Windows shell shows.
// It returns keys, not text: the shell looks each key up with Str(), so the rules stay testable without WinRT.
#include "JsonCodec.h"

#include <optional>
#include <string>

namespace telaviva {

// The kind of a status line. Ok is the positive dot, Warning the orange one (used by the infrared failure states) and
// Neutral the secondary text.
enum class StatusKind { Neutral, Ok, Warning };

struct CameraStatusText {
    // Key of the camera line, looked up as "cameraStatus.<statusKey>": the display status, else the raw status, else "unknown".
    std::string statusKey;
    // Kind of the camera line: Ok while the camera reports a face, Neutral otherwise.
    StatusKind statusKind = StatusKind::Neutral;
    // True for permission, busy, unavailable and error. Only permission links to the Windows privacy setting.
    bool attention = false;
    // "cameraSensor.infrared" when the face or absence came from the infrared sensor and the camera is ready; none otherwise.
    std::optional<std::string> sensorSuffixKey;
    // "infraredStatus.<name>" for the infrared line; none for off and none, where the line is hidden.
    std::optional<std::string> infraredKey;
    // Kind of the infrared line: Ok for active, Neutral for ready, Warning for the failure states.
    StatusKind infraredKind = StatusKind::Neutral;
};

// Derives the camera and infrared keys from one camera snapshot. Pure: no text, no clock and no WinRT.
CameraStatusText cameraStatusText(const CameraSnapshot& camera);

}  // namespace telaviva
