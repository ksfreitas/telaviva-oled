#pragma once
// Face confidence setting shared by the Settings UI and the presence detector. Settings hold percentages;
// the detector takes a fraction from 0 to 1.
#include <cmath>
#include <optional>

namespace telaviva {

inline constexpr int kFaceConfidenceMinPercent = 30;
inline constexpr int kFaceConfidenceMaxPercent = 90;
inline constexpr int kFaceConfidenceStepPercent = 5;
inline constexpr int kFaceConfidenceDefaultPercent = 50;

// Percent from the settings to the detector's minimum; 50 gives exactly 0.5f.
inline float faceConfidenceFraction(double percent)
{
    return static_cast<float>(percent / 100.0);
}

// Whole percentage shown in Settings, rounded down so it never appears to reach a minimum it did not.
// The 0.001 keeps a float such as 0.65f, stored just under 0.65, reading as 65.
inline std::optional<int> faceReadingPercent(std::optional<double> confidence)
{
    // NaN and infinity have no whole-percent reading, and converting them to int is undefined.
    if (!confidence || !std::isfinite(*confidence)) {
        return std::nullopt;
    }
    return static_cast<int>(std::floor(*confidence * 100.0 + 0.001));
}

}  // namespace telaviva
