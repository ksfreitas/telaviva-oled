#pragma once
// Maps camera backend failures onto the core's camera_status values. The
// precedence below keeps a removed device from being reported as a busy one.
#include "CameraSensor.h"

#include <cstdint>

namespace telaviva {

// Facts the backend gathered about a failure. Defaults describe a healthy device.
// sensor names the sensor the failed session was opened on.
struct CameraFailure {
    uint32_t hresult = 0;
    bool devicePresent = true;
    bool deadlineExceeded = false;
    bool startFailed = false;
    bool conversionFailed = false;
    bool inferenceFailed = false;
    CameraSensor sensor = CameraSensor::Color;
    // Infrared-only facts. notShareable: the infrared source cannot be shared. noPartner: no
    // infrared source pairs with the selected camera. noIlluminatedFrame: no illuminated frame arrived.
    bool notShareable = false;
    bool noPartner = false;
    bool noIlluminatedFrame = false;
};

// HRESULTs the classifiers compare, defined once here. The backend and CameraStatus.cpp both use these names.
// kHresultAccessDenied is E_ACCESSDENIED, which MediaCapture returns when camera privacy blocks the app.
inline constexpr uint32_t kHresultAccessDenied = 0x80070005u;
// Infrared HRESULTs of the infrared failure table in contracts.md.
inline constexpr uint32_t kHresultInfraredUnsupported = 0xC00DAFC8u;
inline constexpr uint32_t kHresultInfraredBusy = 0xC00D3704u;

// Values match the camera_status strings in contracts.md.
enum class CameraStatusCode { Permission, Unavailable, Busy, Error };

CameraStatusCode classifyCameraFailure(const CameraFailure& failure);

const char* cameraStatusString(CameraStatusCode code);

// Failure values of infrared_status in contracts.md (off, none, ready and active are not failures).
enum class InfraredStatus { Unusable, Permission, Busy, Unsupported, Error };

InfraredStatus classifyInfraredFailure(const CameraFailure& failure);

const char* infraredStatusName(InfraredStatus status);

}  // namespace telaviva
