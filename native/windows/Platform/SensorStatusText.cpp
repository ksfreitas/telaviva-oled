#include "SensorStatusText.h"

namespace telaviva {

namespace {

// The key suffix of each problem the core names; empty for a problem this build does not name.
std::string problemSuffix(std::string_view problem)
{
    if (problem == "no_sensor") {
        return "noSensor";
    }
    if (problem == "server_disconnected") {
        return "serverDisconnected";
    }
    if (problem == "sensor_offline") {
        return "sensorOffline";
    }
    if (problem == "sensor_waiting") {
        return "sensorWaiting";
    }
    if (problem == "sensor_invalid") {
        return "sensorInvalid";
    }
    return {};
}

}  // namespace

std::string followSubtitleKey(std::string_view followActive, std::string_view sensorFollow)
{
    // A fallback names what takes over: the Laptop screen when the card is followed by it, else manual control.
    if (sensorFollow == "fallback") {
        return followActive == "laptop" ? "flyout.sensorFallbackLaptop" : "flyout.sensorFallbackManual";
    }
    if (followActive == "laptop") {
        return "flyout.followsLaptop";
    }
    if (sensorFollow == "held") {
        return "flyout.sensorHeld";
    }
    if (sensorFollow == "waiting") {
        return "flyout.sensorWaiting";
    }
    if (followActive == "sensor" && sensorFollow == "following") {
        return "flyout.followsSensor";
    }
    return {};
}

std::string sensorPresenceKey(const PresenceSnapshot& presence)
{
    if (presence.state == "present") {
        return "flyout.presence.detected";
    }
    if (presence.state == "absent") {
        return "flyout.presence.absent";
    }
    if (presence.state == "waiting") {
        return "flyout.presence.waiting";
    }
    if (presence.state == "off") {
        return "flyout.presence.off";
    }
    // unknown, or a state this build does not name: the problem explains it when one is known.
    const std::string suffix = problemSuffix(presence.problem);
    if (!suffix.empty()) {
        return "flyout.presence." + suffix;
    }
    return "flyout.presence.unknown";
}

std::string presenceProblemKey(const PresenceSnapshot& presence)
{
    const std::string suffix = problemSuffix(presence.problem);
    return suffix.empty() ? std::string{} : "flyout.presence." + suffix;
}

bool presenceNeedsAttention(const PresenceSnapshot& presence)
{
    return !presenceProblemKey(presence).empty() && presence.problem != "sensor_waiting";
}

std::string keepAwakeAwaitingKey(PresenceSource source)
{
    switch (source) {
    case PresenceSource::Sensor:
        return "keepAwake.status.awaitingSensor";
    case PresenceSource::CameraAndSensor:
        return "keepAwake.status.awaitingBoth";
    case PresenceSource::Camera:
        break;
    }
    return "keepAwake.status.awaiting";
}

std::string sensorBrightnessStatusKey(std::string_view sensorFollow, std::string_view followActive)
{
    if (sensorFollow == "not_configured") {
        return "ambient.sensorStatus.notConfigured";
    }
    if (sensorFollow == "following") {
        return "ambient.sensorStatus.following";
    }
    if (sensorFollow == "held") {
        return "flyout.sensorHeld";
    }
    if (sensorFollow == "calibrating") {
        return "ambient.sensorStatus.calibrating";
    }
    if (sensorFollow == "waiting") {
        return "flyout.sensorWaiting";
    }
    if (sensorFollow == "fallback") {
        return followActive == "laptop" ? "flyout.sensorFallbackLaptop" : "flyout.sensorFallbackManual";
    }
    return {};
}

}  // namespace telaviva
