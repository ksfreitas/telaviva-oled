#pragma once
// Frame analysis seam between the camera lifecycle and the inference host.
// Implementations must not keep frame bytes after a call returns.
#include "ICameraBackend.h"

#include <optional>

namespace telaviva {

// Unusable is returned only for Gray8 frames too dark or too saturated for the model to run.
enum class AnalysisStatus { Absent, Present, InsufficientLight, UsableLight, Error, Unusable };

struct FrameAnalysis {
    AnalysisStatus status = AnalysisStatus::Error;
    // The highest face score. Set only for Present and Absent results.
    std::optional<float> confidence;
};

struct IFrameAnalyzer {
    virtual ~IFrameAnalyzer() = default;
    // Present, Absent, InsufficientLight, Unusable (Gray8 only) or Error. Present when the face confidence
    // reaches minConfidence, a fraction from 0 to 1.
    virtual FrameAnalysis detect(const CameraFrame& frame, float minConfidence) = 0;
    // UsableLight, InsufficientLight or Error. Gray8 frames are not assessed and give Error.
    virtual FrameAnalysis assessLight(const CameraFrame& frame) = 0;
    // Drops the detector now instead of waiting for the idle timer.
    virtual void releaseIdle() = 0;
};

}  // namespace telaviva
