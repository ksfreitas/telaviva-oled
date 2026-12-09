#include "TestHarness.h"

#include "../Platform/OsdPlacement.h"

using telaviva::kOsdWidthDip;
using telaviva::OsdRect;
using telaviva::OsdSizeDip;
using telaviva::osdPlace;

namespace {

// The OSD is kOsdWidthDip DIP wide and 76 DIP high.
OsdRect placeOsd(const OsdRect& workArea, unsigned dpi)
{
    return osdPlace(workArea, dpi, OsdSizeDip{kOsdWidthDip, 76});
}

bool sameRect(const OsdRect& a, const OsdRect& b)
{
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

}  // namespace

TEST(osd_placement_100_percent_is_centred_above_the_bottom_gap)
{
    // 300x76 px; the bottom is 16 px above the work-area bottom at 1040.
    CHECK(sameRect(placeOsd(OsdRect{0, 0, 1920, 1040}, 96u), OsdRect{810, 948, 1110, 1024}));
}

TEST(osd_placement_125_percent_scales_size_gap_and_centring)
{
    // 375x95 px with a 20 px gap. The centring offset is 772.5 px, which rounds away from zero to 773.
    CHECK(sameRect(placeOsd(OsdRect{0, 0, 1920, 1040}, 120u), OsdRect{773, 925, 1148, 1020}));
}

TEST(osd_placement_175_percent_scales_size_gap_and_centring)
{
    // 525x133 px with a 28 px gap. The centring offset is 697.5 px, which rounds to 698.
    CHECK(sameRect(placeOsd(OsdRect{0, 0, 1920, 1040}, 168u), OsdRect{698, 879, 1223, 1012}));
}

TEST(osd_placement_left_taskbar_centres_on_the_work_area)
{
    // The work area starts at x=64 because of a taskbar on the left: 1856 px wide, centred at 842.
    CHECK(sameRect(placeOsd(OsdRect{64, 0, 1920, 1040}, 96u), OsdRect{842, 948, 1142, 1024}));
}

TEST(osd_placement_negative_origin_monitor)
{
    // A monitor placed to the left of the primary has a negative x.
    CHECK(sameRect(placeOsd(OsdRect{-1920, 0, 0, 1040}, 96u), OsdRect{-1110, 948, -810, 1024}));
}

TEST(osd_placement_auto_hide_taskbar_uses_the_full_screen_bottom)
{
    // With an auto-hide taskbar the work area is the whole 1080 px screen, so the gap is measured from 1080.
    CHECK(sameRect(placeOsd(OsdRect{0, 0, 1920, 1080}, 96u), OsdRect{810, 988, 1110, 1064}));
}
