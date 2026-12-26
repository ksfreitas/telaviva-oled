#include "CameraStatusText.h"

namespace telaviva {

namespace {

// The display statuses the camera line warns about. Only permission links to the Windows privacy setting.
bool attentionStatus(const std::string& status)
{
    return status == "permission" || status == "busy" || status == "unavailable" || status == "error";
}

// The infrared statuses that are failures. The color sensor is used until the retry.
bool infraredFailure(const std::string& status)
{
    return status == "unusable" || status == "permission" || status == "busy" || status == "unsupported" ||
        status == "error";
}

}  // namespace

CameraStatusText cameraStatusText(const CameraSnapshot& camera)
{
    CameraStatusText text;

    // The display status when present, else the raw status, as AppText.cameraStatus does on macOS.
    if (!camera.displayStatus.empty()) {
        text.statusKey = camera.displayStatus;
    } else if (!camera.status.empty()) {
        text.statusKey = camera.status;
    } else {
        text.statusKey = "unknown";
    }
    text.attention = attentionStatus(text.statusKey);
    // The camera dot is positive only while the camera reports a face (presence "present"), as on macOS. Every other
    // state stays neutral; the attention states warn through text.attention and the warning bar, not through the dot.
    if (camera.presence && *camera.presence == "present") {
        text.statusKind = StatusKind::Ok;
    }

    // The suffix names the sensor behind a face or absence result. A presence result is only meaningful while the
    // camera is ready, so any other display status gets no suffix even when presence is stale.
    const bool presenceShown = camera.presence && (*camera.presence == "present" || *camera.presence == "absent");
    const bool infraredSensor = camera.presenceSensor && *camera.presenceSensor == "infrared";
    if (presenceShown && infraredSensor && camera.displayStatus == "ready") {
        text.sensorSuffixKey = std::string("cameraSensor.infrared");
    }

    // off and none hide the infrared line, so they get no key.
    const std::string& infrared = camera.infraredStatus;
    if (infrared == "ready") {
        text.infraredKey = std::string("infraredStatus.ready");
        text.infraredKind = StatusKind::Neutral;
    } else if (infrared == "active") {
        text.infraredKey = std::string("infraredStatus.active");
        text.infraredKind = StatusKind::Ok;
    } else if (infraredFailure(infrared)) {
        text.infraredKey = "infraredStatus." + infrared;
        text.infraredKind = StatusKind::Warning;
    }

    return text;
}

}  // namespace telaviva
