#pragma once
// Window placement for the on-screen indicator, in physical pixels. Pure arithmetic with no
// OS headers. The work area is the monitor's rcWork, so the taskbar edge is already excluded.
namespace telaviva {

struct OsdRect {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;
};

// Width of the indicator window in device-independent pixels (DIP, 96 per inch).
constexpr int kOsdWidthDip = 300;

// Size in device-independent pixels (DIP, 96 per inch).
struct OsdSizeDip {
    int width = kOsdWidthDip;
    int height = 0;
};

// Returns the window rect in physical pixels for a monitor with the given dpi. The window is
// centred horizontally on the work area, and its bottom edge is 16 DIP above the work-area bottom.
// The size and the gap are scaled by dpi / 96 and rounded to whole pixels. The centring offset
// is rounded the same way, so a half pixel rounds away from zero.
OsdRect osdPlace(const OsdRect& workArea, unsigned dpi, const OsdSizeDip& sizeDip);

}  // namespace telaviva
