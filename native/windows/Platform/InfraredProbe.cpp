#include "InfraredProbe.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace telaviva {

namespace {

// Grid samples per axis, at most. The step is ceil(length / kGridPoints), as in the inference crate.
constexpr std::size_t kGridPoints = 64;
// Gray8 values at or above this level count as saturated (IR_SATURATION_LEVEL in the inference crate).
constexpr uint8_t kSaturationLevel = 250;

// The frame layout the detector reads: stride at least the width, and stride * height bytes present.
bool validFrame(std::size_t pixelCount, int width, int height, int stride)
{
    if (width <= 0 || height <= 0 || stride < width) {
        return false;
    }
    const std::size_t needed = static_cast<std::size_t>(stride) * static_cast<std::size_t>(height);
    return pixelCount >= needed;
}

// Distance between grid samples along an axis of the given length: ceil(length / 64), never 0.
std::size_t gridStep(std::size_t length)
{
    const std::size_t step = (length + kGridPoints - 1) / kGridPoints;
    return step == 0 ? 1 : step;
}

// Calls visit with each grid sample of a valid frame, row by row. The grid starts at the top-left pixel.
template <typename Visit>
void visitGrid(const std::vector<uint8_t>& pixels, int width, int height, int stride, Visit&& visit)
{
    const std::size_t columns = static_cast<std::size_t>(width);
    const std::size_t rows = static_cast<std::size_t>(height);
    const std::size_t rowBytes = static_cast<std::size_t>(stride);
    const std::size_t stepX = gridStep(columns);
    const std::size_t stepY = gridStep(rows);
    for (std::size_t y = 0; y < rows; y += stepY) {
        for (std::size_t x = 0; x < columns; x += stepX) {
            visit(pixels[y * rowBytes + x]);
        }
    }
}

// The smallest level whose cumulative count reaches rank (counting from 1). rank must not exceed the total count.
int levelAtRank(const std::array<std::size_t, 256>& histogram, std::size_t rank)
{
    std::size_t cumulative = 0;
    for (std::size_t level = 0; level < histogram.size(); ++level) {
        cumulative += histogram[level];
        if (cumulative >= rank) {
            return static_cast<int>(level);
        }
    }
    return 255;
}

// One "label: count (x.x%)" line of the summary, newline-terminated.
std::string countLine(const char* label, std::size_t count, std::size_t samples)
{
    const double percent =
        samples == 0 ? 0.0 : 100.0 * static_cast<double>(count) / static_cast<double>(samples);
    char buffer[128];
    std::snprintf(buffer, sizeof buffer, "%s: %zu (%.1f%%)\n", label, count, percent);
    return buffer;
}

}  // namespace

double meanOf(const std::vector<uint8_t>& pixels, int width, int height, int stride)
{
    if (!validFrame(pixels.size(), width, height, stride)) {
        return 0.0;
    }
    double total = 0.0;
    std::size_t samples = 0;
    visitGrid(pixels, width, height, stride, [&](uint8_t value) {
        total += static_cast<double>(value);
        ++samples;
    });
    return samples == 0 ? 0.0 : total / static_cast<double>(samples);
}

double saturatedFraction(const std::vector<uint8_t>& pixels, int width, int height, int stride)
{
    if (!validFrame(pixels.size(), width, height, stride)) {
        return 0.0;
    }
    std::size_t saturated = 0;
    std::size_t samples = 0;
    visitGrid(pixels, width, height, stride, [&](uint8_t value) {
        ++samples;
        if (value >= kSaturationLevel) {
            ++saturated;
        }
    });
    return samples == 0 ? 0.0 : static_cast<double>(saturated) / static_cast<double>(samples);
}

std::vector<uint8_t> percentileStretch(const std::vector<uint8_t>& pixels, int width, int height, int stride)
{
    if (!validFrame(pixels.size(), width, height, stride)) {
        return {};
    }
    const std::size_t columns = static_cast<std::size_t>(width);
    const std::size_t rows = static_cast<std::size_t>(height);
    const std::size_t rowBytes = static_cast<std::size_t>(stride);
    const std::size_t total = columns * rows;

    // The tight copy holds only the visible pixels, so the histogram never sees stride padding.
    std::vector<uint8_t> tight;
    tight.reserve(total);
    std::array<std::size_t, 256> histogram{};
    for (std::size_t y = 0; y < rows; ++y) {
        for (std::size_t x = 0; x < columns; ++x) {
            const uint8_t value = pixels[y * rowBytes + x];
            tight.push_back(value);
            ++histogram[value];
        }
    }

    // Ranks ceil(total * p / 100) for p = 2 and p = 98. Both are at least 1 and at most total for a non-empty frame.
    const std::size_t lowRank = (total * 2 + 99) / 100;
    const std::size_t highRank = (total * 98 + 99) / 100;
    const int low = levelAtRank(histogram, lowRank);
    const int high = levelAtRank(histogram, highRank);
    if (high <= low) {
        // A flat frame has no range to stretch, so the tight copy is returned as it is.
        return tight;
    }

    const int range = high - low;
    for (uint8_t& value : tight) {
        const int level = value;
        int stretched = 0;
        if (level >= high) {
            stretched = 255;
        } else if (level <= low) {
            stretched = 0;
        } else {
            stretched = ((level - low) * 255 + range / 2) / range;
        }
        value = static_cast<uint8_t>(stretched);
    }
    return tight;
}

void ProbeSummary::add(ProbeStatus status)
{
    ++samples;
    switch (status) {
    case ProbeStatus::Present:
        ++present;
        break;
    case ProbeStatus::Absent:
        ++absent;
        break;
    case ProbeStatus::Unusable:
        ++unusable;
        break;
    case ProbeStatus::Error:
        ++error;
        break;
    }
}

std::string ProbeSummary::toText() const
{
    std::string text = "samples: " + std::to_string(samples) + "\n";
    text += countLine("present", present, samples);
    text += countLine("absent", absent, samples);
    text += countLine("unusable", unusable, samples);
    text += countLine("error", error, samples);
    return text;
}

bool parseProbePreprocessing(const std::string& text, ProbePreprocessing& out)
{
    if (text == "replicate") {
        out = ProbePreprocessing::Replicate;
        return true;
    }
    if (text == "stretch") {
        out = ProbePreprocessing::Stretch;
        return true;
    }
    return false;
}

}  // namespace telaviva
