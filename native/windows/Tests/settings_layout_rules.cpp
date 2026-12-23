// Tests for the Settings layout rules in native/windows/Platform/SettingsLayoutRules.h.
#include "TestHarness.h"

#include "../Platform/SettingsLayoutRules.h"

namespace {

using telaviva::absenceControlsEnabled;
using telaviva::scaledMinimumSize;

}  // namespace

TEST(settingsLayoutRules_absenceControlsNeedBothSwitches)
{
    // Arguments are (lockOnAbsence, presenceProtection).
    CHECK(!absenceControlsEnabled(false, false));
    CHECK(!absenceControlsEnabled(true, false));
    CHECK(!absenceControlsEnabled(false, true));
    CHECK(absenceControlsEnabled(true, true));
}

TEST(settingsLayoutRules_minimumAtBaseDpiIsTheDipSize)
{
    const telaviva::PixelSize size = scaledMinimumSize(760, 560, 96u, 1920, 1080);
    CHECK_EQ(size.width, 760);
    CHECK_EQ(size.height, 560);
}

TEST(settingsLayoutRules_minimumScalesWithDpi)
{
    const telaviva::PixelSize at120 = scaledMinimumSize(760, 560, 120u, 1920, 1080);
    CHECK_EQ(at120.width, 950);
    CHECK_EQ(at120.height, 700);

    const telaviva::PixelSize at144 = scaledMinimumSize(760, 560, 144u, 1920, 1080);
    CHECK_EQ(at144.width, 1140);
    CHECK_EQ(at144.height, 840);
}

TEST(settingsLayoutRules_minimumIsCappedByTheWorkArea)
{
    const telaviva::PixelSize capped = scaledMinimumSize(760, 560, 144u, 1000, 600);
    CHECK_EQ(capped.width, 1000);
    CHECK_EQ(capped.height, 600);
}

TEST(settingsLayoutRules_unknownDpiCountsAsBaseDpi)
{
    const telaviva::PixelSize size = scaledMinimumSize(760, 560, 0u, 1920, 1080);
    CHECK_EQ(size.width, 760);
    CHECK_EQ(size.height, 560);
}

TEST(settingsLayoutRules_nonPositiveWorkAreaSideIsNoLimit)
{
    const telaviva::PixelSize size = scaledMinimumSize(760, 560, 144u, 0, -1);
    CHECK_EQ(size.width, 1140);
    CHECK_EQ(size.height, 840);
}

TEST(settingsLayoutRules_halfPixelRoundsUp)
{
    // 1 DIP at 48 DPI is half a pixel, and 3 DIP is 1.5 pixels; MulDiv rounds both up.
    const telaviva::PixelSize size = scaledMinimumSize(1, 3, 48u, 100, 100);
    CHECK_EQ(size.width, 1);
    CHECK_EQ(size.height, 2);
}
