#include "CameraStatus.h"

namespace telaviva {

CameraStatusCode classifyCameraFailure(const CameraFailure& failure)
{
    // Order matters: a denied or missing device is not a busy camera even if a deadline also fired.
    if (failure.hresult == kHresultAccessDenied) {
        return CameraStatusCode::Permission;
    }
    if (!failure.devicePresent) {
        return CameraStatusCode::Unavailable;
    }
    if (failure.deadlineExceeded || failure.startFailed) {
        return CameraStatusCode::Busy;
    }
    // Conversion and inference errors, and anything unrecognized, count as a camera error.
    return CameraStatusCode::Error;
}

const char* cameraStatusString(CameraStatusCode code)
{
    switch (code) {
    case CameraStatusCode::Permission:
        return "permission";
    case CameraStatusCode::Unavailable:
        return "unavailable";
    case CameraStatusCode::Busy:
        return "busy";
    case CameraStatusCode::Error:
        return "error";
    }
    return "error";
}

InfraredStatus classifyInfraredFailure(const CameraFailure& failure)
{
    // The rules are evaluated in this order, and the first match wins.
    if (failure.noPartner || failure.notShareable || failure.hresult == kHresultInfraredUnsupported) {
        return InfraredStatus::Unsupported;
    }
    if (failure.hresult == kHresultAccessDenied) {
        return InfraredStatus::Permission;
    }
    if (failure.noIlluminatedFrame || failure.deadlineExceeded) {
        return InfraredStatus::Unusable;
    }
    if (failure.startFailed || failure.hresult == kHresultInfraredBusy) {
        return InfraredStatus::Busy;
    }
    // Conversion and inference errors, and anything unrecognized, count as an infrared error.
    return InfraredStatus::Error;
}

const char* infraredStatusName(InfraredStatus status)
{
    switch (status) {
    case InfraredStatus::Unusable:
        return "unusable";
    case InfraredStatus::Permission:
        return "permission";
    case InfraredStatus::Busy:
        return "busy";
    case InfraredStatus::Unsupported:
        return "unsupported";
    case InfraredStatus::Error:
        return "error";
    }
    return "error";
}

}  // namespace telaviva
