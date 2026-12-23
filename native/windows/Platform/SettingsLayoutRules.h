#pragma once
// Layout rules for the Settings window. Header-only and free of WinRT and windows.h so the Tests
// project can include it. Sizes are in physical pixels unless a name says DIP.
#include <algorithm>
#include <cstdint>

namespace telaviva {

// Lock on absence acts on presence results, so its controls stay disabled unless presence
// protection is on as well.
inline bool absenceControlsEnabled(bool lockOnAbsence, bool presenceProtection)
{
    return lockOnAbsence && presenceProtection;
}

struct PixelSize {
    int width = 0;
    int height = 0;
};

// The window's minimum size at dpi, in physical pixels. Each side is the DIP minimum scaled like
// MulDiv(dip, dpi, 96), then capped at the work area side of the monitor the window is on, so a
// small monitor can still show the window. dpi 0 counts as 96, and a non-positive work side means
// there is no work area to cap against.
inline PixelSize scaledMinimumSize(int minWidthDip, int minHeightDip, unsigned dpi, int workWidthPx, int workHeightPx)
{
    const std::int64_t effectiveDpi = dpi == 0 ? 96 : static_cast<std::int64_t>(dpi);
    auto scale = [effectiveDpi](int dip, int workSide) {
        // MulDiv rounds half up for positive values: add half the divisor before dividing.
        const std::int64_t scaled = (static_cast<std::int64_t>(dip) * effectiveDpi + 48) / 96;
        if (workSide <= 0) {
            return static_cast<int>(scaled);
        }
        return static_cast<int>(std::min(scaled, static_cast<std::int64_t>(workSide)));
    };
    return PixelSize{ scale(minWidthDip, workWidthPx), scale(minHeightDip, workHeightPx) };
}

}  // namespace telaviva
