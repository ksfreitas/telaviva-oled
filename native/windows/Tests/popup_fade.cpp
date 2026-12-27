#include "TestHarness.h"

#include "../Platform/PopupFade.h"

namespace {

int alphaAt(telaviva::PopupFade& fade, std::int64_t nowMs)
{
    return static_cast<int>(fade.alpha(nowMs));
}

}  // namespace

TEST(popup_fade_starts_opaque_and_idle)
{
    // A new flyout is opaque and has no run in progress.
    telaviva::PopupFade fade;
    CHECK(!fade.active());
    CHECK_EQ(alphaAt(fade, 0), 255);
}

TEST(popup_fade_in_runs_150_ms_linear)
{
    // From invisible, a show takes 150 ms and rises in a straight line: 127.5 at the midpoint rounds to 128.
    telaviva::PopupFade fade;
    fade.reset(0.0);
    fade.startIn(1000);
    CHECK_EQ(alphaAt(fade, 1000), 0);
    CHECK_EQ(alphaAt(fade, 1075), 128);
    CHECK(fade.active());
    CHECK_EQ(alphaAt(fade, 1150), 255);
    CHECK(!fade.active());
}

TEST(popup_fade_out_runs_100_ms_linear)
{
    // From opaque, a hide takes 100 ms and falls in a straight line.
    telaviva::PopupFade fade;
    fade.startOut(0);
    CHECK_EQ(alphaAt(fade, 50), 128);
    CHECK_EQ(alphaAt(fade, 100), 0);
    CHECK(!fade.active());
}

TEST(popup_fade_finished_run_holds_its_end)
{
    // After a hide has finished, the flyout stays invisible.
    telaviva::PopupFade fade;
    fade.startOut(0);
    CHECK_EQ(alphaAt(fade, 100), 0);
    CHECK_EQ(alphaAt(fade, 500), 0);
}

TEST(popup_fade_interrupted_fade_in_fades_out_from_current)
{
    // A hide requested halfway through a show starts at 0.5 and takes half of 100 ms, so 50 ms.
    telaviva::PopupFade fade;
    fade.reset(0.0);
    fade.startIn(0);
    fade.startOut(75);
    CHECK_EQ(alphaAt(fade, 75), 128);
    CHECK_EQ(alphaAt(fade, 100), 64);
    CHECK_EQ(alphaAt(fade, 125), 0);
    CHECK(!fade.active());
}

TEST(popup_fade_interrupted_fade_out_fades_in_from_current)
{
    // A show requested halfway through a hide starts at 0.5 and takes half of 150 ms, so 75 ms.
    telaviva::PopupFade fade;
    fade.startOut(0);
    fade.startIn(50);
    CHECK_EQ(alphaAt(fade, 50), 128);
    CHECK_EQ(alphaAt(fade, 125), 255);
    CHECK(!fade.active());
}

TEST(popup_fade_zero_distance_ends_at_once)
{
    // A show requested while already opaque has no distance to cover and ends on the same tick.
    telaviva::PopupFade fade;
    fade.startIn(10);
    CHECK_EQ(alphaAt(fade, 10), 255);
    CHECK(!fade.active());
}

TEST(popup_fade_time_before_start_keeps_the_start)
{
    // A time earlier than the run's start holds the starting opacity and keeps the run going.
    telaviva::PopupFade fade;
    fade.reset(0.0);
    fade.startIn(100);
    CHECK_EQ(alphaAt(fade, 90), 0);
    CHECK(fade.active());
}

TEST(popup_fade_reset_stops_a_run)
{
    // reset() cancels a hide in progress and holds the new opacity.
    telaviva::PopupFade fade;
    fade.startOut(0);
    fade.reset(1.0);
    CHECK(!fade.active());
    CHECK_EQ(alphaAt(fade, 50), 255);
}
