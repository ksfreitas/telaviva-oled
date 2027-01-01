#pragma once
// Settings draft edited by the Settings UI and the update_settings payloads built from it.
// The core validates on submit, but clamping here keeps one bad slider value from
// rejecting a whole save. Camera choice and ambient curves travel through other paths.
#include "JsonCodec.h"

#include <map>
#include <optional>
#include <set>
#include <string>

namespace telaviva {

struct SettingsDraft {
    std::string locale = "auto";
    bool launchAtLogin = false;
    bool presenceProtectionEnabled = false;
    double presenceSamplingIntervalS = 10;
    double returnSamplingIntervalS = 0.5;
    bool suspendPresenceOnBattery = true;
    double presenceMinBrightnessPercent = 20;
    bool alwaysOnCamera = false;
    bool screensaverProtectionEnabled = false;
    bool keepAwakeWithPresence = false;
    bool hardwareKeysEnabled = false;
    bool osdBrightnessEnabled = true;
    bool osdVolumeEnabled = false;
    int brightnessKeyStep = 5;
    int volumeKeyStep = 5;
    bool ambientFollowEnabled = false;
    bool builtinAutoBrightnessOffOnProtection = false;
    std::map<std::string, double> screensaverTargets;
    // Keyed by display id (a monitor id or "builtin"), like screensaverTargets.
    std::map<std::string, double> presenceMinBrightnessByDisplay;
    std::set<std::string> protectionDisabled;
    std::string inferenceDevice = "auto";
    bool lockOnAbsence = false;
    // Seconds between arming and the confirming sample, 1 to 300 in whole seconds.
    double lockDelayS = 5;
    // Action taken after a confirmed absence: lock or screensaver.
    std::string absenceAction = "lock";
    // Infrared presence detection, on by default as the core defaults it.
    bool infraredPresence = true;
    // Minimum face confidence in percent, 30 to 90.
    double faceConfidencePercent = 50;
};

SettingsDraft draftFromSnapshotSettings(const SettingsSnapshot& settings);

// Clamps every value to the core's accepted range. NaN numeric values become the
// field default; NaN screensaver targets are dropped because no default is meaningful.
// The presence threshold, global and per-display, clamps to 1..90 (a stored 0 is raised
// to 1), and NaN becomes the default (20 globally). The return interval defaults to 0.5 s.
// The lock delay rounds to whole seconds, then clamps to 1..300; NaN becomes 5.
// The face confidence clamps to 30..90 percent; NaN becomes 50.
// Locales other than auto, en-US and pt-BR become auto. Empty or over-512-byte keys
// are dropped. protection_disabled keeps at most 128 entries, the core's limit.
// An inference device other than auto, cpu, ane, gpu or a gpu:vvvv:dddd:n selector
// (lowercase hex, 1-3 digit ordinal, at most 32 bytes) becomes auto.
// An absence action other than lock or screensaver becomes lock.
SettingsDraft clampToCoreRanges(SettingsDraft draft);

// Returns the complete update_settings message. Never includes selected_camera_id,
// camera_history, monitored_display_id, monitored_display_history, ambient_curves or
// schema_version, because the core rejects unknown keys or sends them by their own command.
std::string buildSettingsPayload(const SettingsDraft& draft);

// Returns the update_settings message that sets or clears (nullopt, empty or over 512 bytes) the camera.
std::string buildSelectCameraPayload(const std::optional<std::string>& cameraId);

// Returns the update_settings message that sets or clears (nullopt, empty or over 512 bytes) the
// monitored display. Automatic is nullopt. The reserved id "builtin" is accepted.
std::string buildSelectMonitoredDisplayPayload(const std::optional<std::string>& displayId);

// Returns the update_settings message that replaces the whole sensors object. Only this payload carries it,
// so an unrelated save never re-sends the Home Assistant configuration.
std::string buildSensorsPayload(const SensorSettings& sensors);

// Returns the one update_settings message that sets the Laptop following switch and the whole sensors object together, so
// the Automatic brightness source changes in a single command.
std::string buildBrightnessSourcePayload(bool ambientFollowEnabled, const SensorSettings& sensors);

}  // namespace telaviva
