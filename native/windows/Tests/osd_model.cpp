#include "TestHarness.h"

#include "../Platform/OsdModel.h"

#include <chrono>
#include <cmath>
#include <cstddef>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

using telaviva::OsdCancel;
using telaviva::OsdContent;
using telaviva::OsdModel;
using telaviva::OsdSchedule;
using telaviva::osdAnnounceKey;
using telaviva::osdFillPlaceholders;
using telaviva::osdResolveValue;
using telaviva::osdSliderFraction;
using telaviva::osdValueText;

namespace {

// One timer the model armed. It is live until it is cancelled or fired.
struct FakeTimer {
    std::chrono::milliseconds delay{0};
    std::chrono::milliseconds due{0};  // virtual time at which it fires
    std::function<void()> action;
    bool cancelled = false;
    bool fired = false;

    bool isLive() const { return !cancelled && !fired; }
};

// Records every timer the model arms. Tests fire timers by hand, including cancelled ones,
// to check that the model ignores a late fire. Time is virtual: advance() moves it forward.
struct FakeScheduler {
    std::vector<std::shared_ptr<FakeTimer>> timers;
    std::chrono::milliseconds now{0};

    OsdSchedule schedule()
    {
        return [this](std::chrono::milliseconds delay, std::function<void()> action) -> OsdCancel {
            auto timer = std::make_shared<FakeTimer>();
            timer->delay = delay;
            timer->due = now + delay;
            timer->action = std::move(action);
            timers.push_back(timer);
            return [timer] { timer->cancelled = true; };
        };
    }

    // Moves time forward by this amount, firing every live timer that comes due, earliest first.
    void advance(std::chrono::milliseconds by)
    {
        const std::chrono::milliseconds end = now + by;
        for (;;) {
            std::shared_ptr<FakeTimer> next;
            for (const auto& timer : timers) {
                if (timer->isLive() && timer->due <= end && (!next || timer->due < next->due)) {
                    next = timer;
                }
            }
            if (!next) {
                break;
            }
            now = next->due;
            next->fired = true;
            next->action();
        }
        now = end;
    }

    // Timers armed with this delay, cancelled or not.
    int armedCount(std::chrono::milliseconds delay) const
    {
        int count = 0;
        for (const auto& timer : timers) {
            if (timer->delay == delay) {
                ++count;
            }
        }
        return count;
    }

    // Timers armed with this delay that are neither cancelled nor fired.
    int liveCount(std::chrono::milliseconds delay) const
    {
        int count = 0;
        for (const auto& timer : timers) {
            if (timer->delay == delay && timer->isLive()) {
                ++count;
            }
        }
        return count;
    }

    // Fires the first live timer with this delay. Returns false when there is none.
    bool fireLive(std::chrono::milliseconds delay)
    {
        std::shared_ptr<FakeTimer> target;
        for (const auto& timer : timers) {
            if (timer->delay == delay && timer->isLive()) {
                target = timer;
                break;
            }
        }
        if (!target) {
            return false;
        }
        target->fired = true;
        target->action();
        return true;
    }

    // Fires the timer at index whether or not it was cancelled. This is a late fire.
    void fireAt(std::size_t index)
    {
        const std::shared_ptr<FakeTimer> target = timers[index];
        target->fired = true;
        target->action();
    }
};

// Counts the model's callbacks and keeps the last value that any of them reported.
struct Recorder {
    int shows = 0;
    int updates = 0;
    int announces = 0;
    int hides = 0;
    double lastValue = -1;
};

void attach(OsdModel& model, Recorder& rec)
{
    model.onShow = [&rec](const OsdContent& content) {
        ++rec.shows;
        rec.lastValue = content.value;
    };
    model.onUpdate = [&rec](const OsdContent& content) {
        ++rec.updates;
        rec.lastValue = content.value;
    };
    model.onAnnounce = [&rec](const OsdContent& content) {
        ++rec.announces;
        rec.lastValue = content.value;
    };
    model.onHide = [&rec] { ++rec.hides; };
}

OsdContent contentWith(double value)
{
    OsdContent content;
    content.monitorId = "monitor-1";
    content.monitorName = "Test monitor";
    content.value = value;
    return content;
}

bool nearly(double a, double b)
{
    return std::fabs(a - b) < 1e-9;
}

// True when the optional holds exactly this value.
bool holds(const std::optional<double>& value, double expected)
{
    return value.has_value() && *value == expected;
}

}  // namespace

TEST(osd_model_first_show_calls_on_show_and_arms_one_hide_and_one_announce)
{
    FakeScheduler scheduler;
    Recorder rec;
    OsdModel model(scheduler.schedule());
    attach(model, rec);

    model.show(contentWith(41));

    CHECK(model.visible());
    CHECK_EQ(rec.shows, 1);
    CHECK_EQ(rec.updates, 0);
    CHECK_EQ(rec.lastValue, 41.0);
    CHECK_EQ(scheduler.liveCount(OsdModel::kHideDelay), 1);
    CHECK_EQ(scheduler.liveCount(OsdModel::kAnnounceDelay), 1);
    CHECK(model.hasPendingTimers());
}

TEST(osd_model_second_show_calls_on_update_and_rearms_both_timers)
{
    FakeScheduler scheduler;
    Recorder rec;
    OsdModel model(scheduler.schedule());
    attach(model, rec);

    model.show(contentWith(41));
    model.show(contentWith(42));

    CHECK_EQ(rec.shows, 1);
    CHECK_EQ(rec.updates, 1);
    CHECK_EQ(rec.lastValue, 42.0);
    CHECK_EQ(scheduler.armedCount(OsdModel::kHideDelay), 2);
    CHECK_EQ(scheduler.armedCount(OsdModel::kAnnounceDelay), 2);
    CHECK_EQ(scheduler.liveCount(OsdModel::kHideDelay), 1);
    CHECK_EQ(scheduler.liveCount(OsdModel::kAnnounceDelay), 1);
}

TEST(osd_model_update_changed_value_rearms_both_timers)
{
    FakeScheduler scheduler;
    Recorder rec;
    OsdModel model(scheduler.schedule());
    attach(model, rec);

    model.show(contentWith(41));
    model.update(55);

    CHECK_EQ(rec.updates, 1);
    CHECK_EQ(rec.lastValue, 55.0);
    CHECK_EQ(model.content().value, 55.0);
    // Both timers were re-armed: each kind has two armings and one live timer.
    CHECK_EQ(scheduler.armedCount(OsdModel::kHideDelay), 2);
    CHECK_EQ(scheduler.liveCount(OsdModel::kHideDelay), 1);
    CHECK_EQ(scheduler.armedCount(OsdModel::kAnnounceDelay), 2);
    CHECK_EQ(scheduler.liveCount(OsdModel::kAnnounceDelay), 1);

    CHECK(scheduler.fireLive(OsdModel::kAnnounceDelay));
    CHECK_EQ(rec.announces, 1);
    CHECK_EQ(rec.lastValue, 55.0);
}

TEST(osd_model_value_change_restarts_the_hide_delay)
{
    FakeScheduler scheduler;
    Recorder rec;
    OsdModel model(scheduler.schedule());
    attach(model, rec);

    model.show(contentWith(41));
    scheduler.advance(std::chrono::milliseconds(1400));
    model.update(55);
    scheduler.advance(std::chrono::milliseconds(200));
    // 1.6 s after show, but only 0.2 s after the last change: still visible.
    CHECK(model.visible());
    CHECK_EQ(rec.hides, 0);

    scheduler.advance(std::chrono::milliseconds(1400));
    // 1.5 s after the last change: hidden. Both announces ran: for the first value (0.4 s) and the new one (1.8 s).
    CHECK(!model.visible());
    CHECK_EQ(rec.hides, 1);
    CHECK_EQ(rec.announces, 2);
    CHECK(!model.hasPendingTimers());
}

TEST(osd_model_update_with_unchanged_value_does_nothing)
{
    FakeScheduler scheduler;
    Recorder rec;
    OsdModel model(scheduler.schedule());
    attach(model, rec);

    model.show(contentWith(41));
    model.update(41);

    CHECK_EQ(rec.updates, 0);
    CHECK_EQ(scheduler.armedCount(OsdModel::kHideDelay), 1);
    CHECK_EQ(scheduler.armedCount(OsdModel::kAnnounceDelay), 1);
}

TEST(osd_model_update_while_hidden_does_nothing)
{
    FakeScheduler scheduler;
    Recorder rec;
    OsdModel model(scheduler.schedule());
    attach(model, rec);

    model.update(55);
    CHECK(!model.visible());
    CHECK_EQ(rec.updates, 0);
    CHECK_EQ(scheduler.armedCount(OsdModel::kAnnounceDelay), 0);

    // After a hide the model is hidden again, so an update still does nothing.
    model.show(contentWith(41));
    model.hide();
    model.update(55);
    CHECK_EQ(rec.updates, 0);
    CHECK(!model.hasPendingTimers());
}

TEST(osd_model_firing_hide_calls_on_hide_and_leaves_no_pending_timers)
{
    FakeScheduler scheduler;
    Recorder rec;
    OsdModel model(scheduler.schedule());
    attach(model, rec);

    model.show(contentWith(41));
    CHECK(scheduler.fireLive(OsdModel::kHideDelay));

    CHECK(!model.visible());
    CHECK_EQ(rec.hides, 1);
    CHECK_EQ(rec.announces, 0);
    CHECK(!model.hasPendingTimers());
    CHECK_EQ(scheduler.liveCount(OsdModel::kAnnounceDelay), 0);
}

TEST(osd_model_hide_cancels_both_timers)
{
    FakeScheduler scheduler;
    Recorder rec;
    OsdModel model(scheduler.schedule());
    attach(model, rec);

    model.show(contentWith(41));
    model.hide();

    CHECK(!model.visible());
    CHECK_EQ(rec.hides, 1);
    CHECK(!model.hasPendingTimers());
    CHECK_EQ(scheduler.liveCount(OsdModel::kHideDelay), 0);
    CHECK_EQ(scheduler.liveCount(OsdModel::kAnnounceDelay), 0);
}

TEST(osd_model_hide_while_hidden_does_not_call_on_hide)
{
    FakeScheduler scheduler;
    Recorder rec;
    OsdModel model(scheduler.schedule());
    attach(model, rec);

    model.hide();
    CHECK_EQ(rec.hides, 0);

    model.show(contentWith(41));
    model.hide();
    model.hide();
    CHECK_EQ(rec.hides, 1);
}

TEST(osd_model_cancelled_timers_firing_late_do_nothing)
{
    FakeScheduler scheduler;
    Recorder rec;
    OsdModel model(scheduler.schedule());
    attach(model, rec);

    model.show(contentWith(41));  // timers 0 (hide) and 1 (announce)
    model.show(contentWith(42));  // cancels 0 and 1, arms 2 (hide) and 3 (announce)

    scheduler.fireAt(0);
    scheduler.fireAt(1);
    CHECK(model.visible());
    CHECK_EQ(rec.hides, 0);
    CHECK_EQ(rec.announces, 0);
    CHECK(model.hasPendingTimers());

    model.hide();  // cancels 2 and 3
    scheduler.fireAt(2);
    scheduler.fireAt(3);
    CHECK_EQ(rec.hides, 1);
    CHECK_EQ(rec.announces, 0);
    CHECK(!model.hasPendingTimers());
}

TEST(osd_model_hidden_model_has_no_pending_timers)
{
    FakeScheduler scheduler;
    Recorder rec;
    OsdModel model(scheduler.schedule());
    attach(model, rec);

    CHECK(!model.visible());
    CHECK(!model.hasPendingTimers());
    CHECK_EQ(scheduler.armedCount(OsdModel::kHideDelay), 0);
    CHECK_EQ(scheduler.armedCount(OsdModel::kAnnounceDelay), 0);

    model.show(contentWith(41));
    model.hide();
    CHECK(!model.hasPendingTimers());
}

TEST(osd_model_destruction_cancels_live_timers)
{
    FakeScheduler scheduler;
    {
        OsdModel model(scheduler.schedule());
        model.show(contentWith(41));
        CHECK_EQ(scheduler.liveCount(OsdModel::kHideDelay), 1);
    }
    CHECK_EQ(scheduler.liveCount(OsdModel::kHideDelay), 0);
    CHECK_EQ(scheduler.liveCount(OsdModel::kAnnounceDelay), 0);
}

TEST(osd_resolve_value_draft_wins_unless_failed)
{
    CHECK(holds(osdResolveValue(40.0, false, 30.0), 40.0));
    CHECK(holds(osdResolveValue(40.0, true, 30.0), 30.0));
    CHECK(holds(osdResolveValue(std::nullopt, false, 30.0), 30.0));
    CHECK(holds(osdResolveValue(std::nullopt, true, 30.0), 30.0));
    CHECK(!osdResolveValue(40.0, true, std::nullopt).has_value());
    CHECK(!osdResolveValue(std::nullopt, false, std::nullopt).has_value());
}

TEST(osd_value_text_rounds_and_clamps)
{
    CHECK_EQ(osdValueText(41), std::string("41"));
    CHECK_EQ(osdValueText(0), std::string("0"));
    CHECK_EQ(osdValueText(100), std::string("100"));
    CHECK_EQ(osdValueText(40.4), std::string("40"));
    CHECK_EQ(osdValueText(40.6), std::string("41"));
    CHECK_EQ(osdValueText(99.6), std::string("100"));
    CHECK_EQ(osdValueText(-5), std::string("0"));
    CHECK_EQ(osdValueText(120), std::string("100"));
}

TEST(osd_slider_fraction_maps_percent_and_mutes_to_zero)
{
    CHECK(nearly(osdSliderFraction(41), 0.41));
    CHECK(nearly(osdSliderFraction(100), 1.0));
    CHECK(nearly(osdSliderFraction(0), 0.0));
    CHECK(nearly(osdSliderFraction(-5), 0.0));
    CHECK(nearly(osdSliderFraction(150), 1.0));

    const OsdContent muted = contentWith(0);
    CHECK(muted.muted());
    CHECK(nearly(osdSliderFraction(muted.value), 0.0));
    CHECK(!contentWith(41).muted());
}

TEST(osd_value_between_zero_and_half_percent_reads_zero_but_is_not_muted)
{
    // Rounding applies to the text only. A value in (0, 0.5) reads "0", while muted() still follows value <= 0.
    CHECK_EQ(osdValueText(0.25), std::string("0"));
    CHECK_EQ(osdValueText(0.4), std::string("0"));
    CHECK(!contentWith(0.25).muted());
    CHECK(!contentWith(0.4).muted());
    // The slider does not round: any positive value gives a non-zero fraction.
    CHECK(nearly(osdSliderFraction(0.25), 0.0025));
    // 0.5 rounds away from zero, so it reads "1".
    CHECK_EQ(osdValueText(0.5), std::string("1"));
    CHECK(!contentWith(0.5).muted());
}

TEST(osd_value_nan_reads_zero_in_text_and_slider_but_is_not_muted)
{
    // NaN fails both comparisons in osdValueText and osdSliderFraction, so both read it as 0.
    // muted() is value <= 0, which is false for NaN, so the announcement key stays the volume key.
    const double nan = std::numeric_limits<double>::quiet_NaN();
    CHECK_EQ(osdValueText(nan), std::string("0"));
    CHECK(nearly(osdSliderFraction(nan), 0.0));
    CHECK(!contentWith(nan).muted());
}

TEST(osd_fill_placeholders_replaces_both_placeholders)
{
    CHECK(osdFillPlaceholders(L"Volume of {0}: {1}%", L"Dell U2720Q", L"41") == L"Volume of Dell U2720Q: 41%");
    CHECK(osdFillPlaceholders(L"Volume of {0}: muted", L"Dell U2720Q", L"0") == L"Volume of Dell U2720Q: muted");
}

TEST(osd_fill_placeholders_never_rescans_a_substituted_value)
{
    // A monitor name that contains "{1}" must stay literal; it is not replaced by the second value.
    CHECK(osdFillPlaceholders(L"Volume of {0}: {1}%", L"Desk {1} panel", L"41") ==
          L"Volume of Desk {1} panel: 41%");
    // The same holds for a value that contains "{0}".
    CHECK(osdFillPlaceholders(L"Volume of {0}: {1}%", L"Desk", L"{0}") == L"Volume of Desk: {0}%");
}

TEST(osd_fill_placeholders_without_placeholders_copies_the_format)
{
    CHECK(osdFillPlaceholders(L"Volume muted", L"unused", L"unused") == L"Volume muted");
    CHECK(osdFillPlaceholders(L"{2}{", L"a", L"b") == L"{2}{");
    CHECK(osdFillPlaceholders(L"", L"a", L"b") == L"");
}

TEST(osd_announce_key_is_volume_or_muted)
{
    CHECK_EQ(osdAnnounceKey(contentWith(41)), std::string("osd.announce.volume"));
    CHECK_EQ(osdAnnounceKey(contentWith(100)), std::string("osd.announce.volume"));
    CHECK_EQ(osdAnnounceKey(contentWith(0)), std::string("osd.announce.muted"));
}
