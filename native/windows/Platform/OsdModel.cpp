#include "OsdModel.h"

#include <cmath>
#include <cstddef>
#include <utility>

namespace telaviva {

std::optional<double> osdResolveValue(std::optional<double> draft, bool draftFailed, std::optional<double> confirmed)
{
    if (draft.has_value() && !draftFailed) {
        return draft;
    }
    return confirmed;
}

std::string osdValueText(double value)
{
    // NaN fails both comparisons, so it reads as 0.
    if (!(value > 0)) {
        return "0";
    }
    if (value >= 100) {
        return "100";
    }
    return std::to_string(std::lround(value));
}

double osdSliderFraction(double value)
{
    // NaN fails both comparisons, so it reads as muted.
    if (!(value > 0)) {
        return 0;
    }
    if (value >= 100) {
        return 1;
    }
    return value / 100.0;
}

std::wstring osdFillPlaceholders(std::wstring_view format, std::wstring_view first, std::wstring_view second)
{
    std::wstring out;
    out.reserve(format.size() + first.size() + second.size());
    std::size_t i = 0;
    while (i < format.size()) {
        if (format.substr(i, 3) == L"{0}") {
            out.append(first);
            i += 3;
        } else if (format.substr(i, 3) == L"{1}") {
            out.append(second);
            i += 3;
        } else {
            out.push_back(format[i]);
            ++i;
        }
    }
    return out;
}

std::string osdAnnounceKey(const OsdContent& content)
{
    return content.muted() ? "osd.announce.muted" : "osd.announce.volume";
}

OsdModel::OsdModel(OsdSchedule schedule) : schedule_(std::move(schedule)) {}

OsdModel::~OsdModel()
{
    disarm(hideTimer_);
    disarm(announceTimer_);
}

bool OsdModel::visible() const
{
    return visible_;
}

bool OsdModel::hasPendingTimers() const
{
    return hideTimer_.armed || announceTimer_.armed;
}

const OsdContent& OsdModel::content() const
{
    return content_;
}

void OsdModel::show(const OsdContent& next)
{
    const bool wasVisible = visible_;
    content_ = next;
    visible_ = true;
    arm(hideTimer_, kHideDelay, &OsdModel::onHideTimer);
    arm(announceTimer_, kAnnounceDelay, &OsdModel::onAnnounceTimer);
    if (wasVisible) {
        if (onUpdate) {
            onUpdate(content_);
        }
    } else if (onShow) {
        onShow(content_);
    }
}

void OsdModel::update(double value)
{
    if (!visible_ || value == content_.value) {
        return;
    }
    content_.value = value;
    // A change restarts the hide delay and re-announces the new value. Both timers are re-armed before the
    // callback, so a callback that hides the model leaves no timer.
    arm(hideTimer_, kHideDelay, &OsdModel::onHideTimer);
    arm(announceTimer_, kAnnounceDelay, &OsdModel::onAnnounceTimer);
    if (onUpdate) {
        onUpdate(content_);
    }
}

void OsdModel::hide()
{
    disarm(hideTimer_);
    disarm(announceTimer_);
    if (!visible_) {
        return;
    }
    visible_ = false;
    if (onHide) {
        onHide();
    }
}

void OsdModel::arm(Timer& timer, std::chrono::milliseconds delay, Fire fire)
{
    disarm(timer);
    const std::uint64_t token = ++timer.token;
    timer.armed = true;
    OsdCancel cancel = schedule_(delay, [this, &timer, token, fire] {
        // A cancelled or superseded timer that still runs (a late fire) does nothing.
        if (!timer.armed || timer.token != token) {
            return;
        }
        // Copy the captures before clearing timer.cancel: destroying that cancel may free the object
        // that owns this closure, so the closure must not read its captures after the reset.
        OsdModel* self = this;
        const Fire fireLocal = fire;
        timer.armed = false;
        timer.cancel = nullptr;
        (self->*fireLocal)();
    });
    // The scheduler may have fired the timer already; keep the cancel only while the timer is live.
    if (timer.armed && timer.token == token) {
        timer.cancel = std::move(cancel);
    }
}

void OsdModel::disarm(Timer& timer)
{
    timer.armed = false;
    OsdCancel cancel = std::exchange(timer.cancel, nullptr);
    if (cancel) {
        cancel();
    }
}

void OsdModel::onHideTimer()
{
    hide();
}

void OsdModel::onAnnounceTimer()
{
    if (onAnnounce) {
        onAnnounce(content_);
    }
}

}  // namespace telaviva
