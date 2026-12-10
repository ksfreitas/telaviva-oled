#pragma once
// WinRT MediaCapture adapter for ICameraBackend. WinRT and windows.h types stay in the .cpp.
#include "ICameraBackend.h"
#include "IClock.h"

#include <memory>
#include <string>
#include <vector>

namespace telaviva {

class MediaCaptureBackend final : public ICameraBackend {
public:
    // The clock must outlive the backend.
    explicit MediaCaptureBackend(const IClock& clock);
    ~MediaCaptureBackend() override;

    MediaCaptureBackend(const MediaCaptureBackend&) = delete;
    MediaCaptureBackend& operator=(const MediaCaptureBackend&) = delete;

    // Blocks on WinRT async calls, so it must run off the UI thread.
    std::vector<CameraInfo> enumerate() override;
    // Blocks on WinRT async calls. A second open replaces the open session. With CameraSensor::Infrared, cameraId
    // is the color camera and its paired infrared source (findInfraredPartner) is the one opened.
    // A close() that arrives while open() is still starting ends the new session before open() returns. open() then
    // returns false and reports no failure through onFailure, because a requested close is not an error.
    bool open(const std::string& cameraId, double targetFps, CameraSensor sensor,
              ICameraBackendCallbacks& callbacks) override;
    void close() override;
    bool isOpen() const override;

    // Frame source groups as the infrared pairing rules see them, one record per group, built with the same reader and
    // device-fact cache as enumerate(). Diagnostic; the infrared probe uses it. Blocks on WinRT async calls.
    std::vector<CameraGroupRecord> groupRecords() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace telaviva
