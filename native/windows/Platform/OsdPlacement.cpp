#include "OsdPlacement.h"

#include <cmath>

namespace telaviva {

namespace {

// Distance from the work-area bottom to the bottom of the window, in DIP.
constexpr int kBottomGapDip = 16;

}  // namespace

OsdRect osdPlace(const OsdRect& workArea, unsigned dpi, const OsdSizeDip& sizeDip)
{
    const double scale = static_cast<double>(dpi) / 96.0;
    const int width = static_cast<int>(std::lround(sizeDip.width * scale));
    const int height = static_cast<int>(std::lround(sizeDip.height * scale));
    const int gap = static_cast<int>(std::lround(kBottomGapDip * scale));

    const int left = workArea.left + static_cast<int>(std::lround((workArea.right - workArea.left - width) / 2.0));
    const int bottom = workArea.bottom - gap;
    return OsdRect{left, bottom - height, left + width, bottom};
}

}  // namespace telaviva
