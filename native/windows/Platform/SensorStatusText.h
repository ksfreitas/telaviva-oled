#pragma once
// Chooses the resource keys of the sensor parts of the Windows shell: the monitor card caption for sensor following,
// the presence line of the flyout header and its problem line, and the keep awake wait text. It returns keys, not text,
// so the rules stay testable without WinRT. The keys are those of TelaViva/Strings/<locale>/Resources.resw.
#include "JsonCodec.h"

#include <string>
#include <string_view>

namespace telaviva {

// Key of the caption under a monitor's name, or empty when the sensor states add none. follow_active "laptop" gives the
// Laptop caption, or the sensor fallback caption when the sensor is in fallback. Otherwise the sensor states give theirs.
// The caller shows the caption ahead of the status only when the card is followed by the Laptop or its status is ready.
std::string followSubtitleKey(std::string_view followActive, std::string_view sensorFollow);

// Key of the presence line of the flyout header when presence.source is "sensor": "flyout.presence.<state>", or, for
// an unknown state with a problem, "flyout.presence.<problem>". An unknown state or problem name reads as unknown.
std::string sensorPresenceKey(const PresenceSnapshot& presence);

// Key of the problem line that camera_and_sensor shows under the camera line; empty when there is no known problem.
std::string presenceProblemKey(const PresenceSnapshot& presence);

// True when the problem asks for attention, so the header dot turns amber. sensor_waiting shows its line without it.
bool presenceNeedsAttention(const PresenceSnapshot& presence);

// Key of the keep awake wait text for the presence source: awaitingSensor for sensor, awaitingBoth for camera_and_sensor,
// and the camera's own awaiting text otherwise.
std::string keepAwakeAwaitingKey(PresenceSource source);

// Key of the status line under an external monitor on the sensor brightness source, from its sensor_follow state:
// not_configured, following, held, calibrating, waiting, or fallback. A fallback names what takes over: the Laptop screen
// when follow_active is "laptop", else manual control. Empty for off and for a state this build does not name.
std::string sensorBrightnessStatusKey(std::string_view sensorFollow, std::string_view followActive);

}  // namespace telaviva
