#pragma once
// Pure helpers for the --probe-infrared diagnostic: frame statistics on the detector's sampling grid, the
// probe-only percentile stretch, the per-run summary and the preprocessing option. No WinRT and no I/O.
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace telaviva {

// Mean of the Gray8 samples on a grid of at most 64 by 64 points that starts at the top-left pixel, with the step
// ceil(length / 64) on each axis (the grid of the inference crate's mean_luma). Stride aware: row y starts at
// y * stride. Returns 0 for an invalid frame: width or height below 1, stride below width, or fewer than
// stride * height bytes.
double meanOf(const std::vector<uint8_t>& pixels, int width, int height, int stride);

// Fraction of the same grid samples whose value is at least 250. Returns 0 for an invalid frame.
double saturatedFraction(const std::vector<uint8_t>& pixels, int width, int height, int stride);

// Tightly packed copy (stride == width) of the visible width x height pixels, linearly stretched from the 2nd to the
// 98th percentile of all visible pixels to 0..255, values outside the range clamped. A flat frame (p98 <= p2) is
// returned unchanged. Returns an empty vector for an invalid frame.
std::vector<uint8_t> percentileStretch(const std::vector<uint8_t>& pixels, int width, int height, int stride);

// Detector status of one probe sample, as the probe reports it (PRESENT, ABSENT, UNUSABLE, ERROR).
enum class ProbeStatus { Present, Absent, Unusable, Error };

// Counts of one probe run. add() records one sample with its detector status.
struct ProbeSummary {
    std::size_t samples = 0;
    std::size_t present = 0;
    std::size_t absent = 0;
    std::size_t unusable = 0;
    std::size_t error = 0;

    void add(ProbeStatus status);

    // One line per count, newline-terminated: "samples: N", then "present: P (x.x%)", "absent", "unusable" and "error",
    // with percentages of samples (0.0% when there are none).
    std::string toText() const;
};

// Preprocessing applied to Gray8 frames before the detector. Replicate passes the frame as it is; Stretch applies
// percentileStretch first (probe only, see the infrared probe plan).
enum class ProbePreprocessing { Replicate, Stretch };

// Accepts exactly "replicate" or "stretch". Any other text returns false and leaves the output unchanged.
bool parseProbePreprocessing(const std::string& text, ProbePreprocessing& out);

}  // namespace telaviva
