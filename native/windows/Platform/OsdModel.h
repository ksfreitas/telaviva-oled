#pragma once
// Model for the on-screen indicator (OSD): what it shows, and when it shows, updates,
// announces and hides. Timers go through an injected scheduler, so the model needs no
// window or thread, and tests can fire the timers by hand. No OS headers.
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace telaviva {

struct OsdContent {
    std::string monitorId;
    std::string monitorName;
    double value = 0;  // percent 0..100, volume only
    bool muted() const { return value <= 0; }
};

// The draft wins unless it failed; otherwise the confirmed value; otherwise nullopt (do not show).
std::optional<double> osdResolveValue(std::optional<double> draft, bool draftFailed, std::optional<double> confirmed);

// Text for the value without a percent sign, e.g. "41". Rounds to the nearest integer and clamps to 0..100.
std::string osdValueText(double value);

// Fraction 0..1 for the display-only slider. Muted gives 0.
double osdSliderFraction(double value);

// Replaces {0} and {1} in one pass, so a substituted value is never scanned for placeholders.
// Text without placeholders is copied unchanged.
std::wstring osdFillPlaceholders(std::wstring_view format, std::wstring_view first, std::wstring_view second);

// Resource key of the screen reader announcement: "osd.announce.muted" when the content is muted,
// otherwise "osd.announce.volume". Windows has no brightness indicator, so there is no brightness key.
std::string osdAnnounceKey(const OsdContent& content);

// Cancels a scheduled callback. Calling it after the callback has run is harmless.
using OsdCancel = std::function<void()>;

// Arms a one-shot callback after a delay and returns the cancel for it.
using OsdSchedule = std::function<OsdCancel(std::chrono::milliseconds, std::function<void()>)>;

class OsdModel {
public:
    static constexpr std::chrono::milliseconds kHideDelay{1500};
    static constexpr std::chrono::milliseconds kAnnounceDelay{400};

    explicit OsdModel(OsdSchedule schedule);
    // Cancels the live timers. The timers capture this, so the model is neither copied nor moved.
    ~OsdModel();
    OsdModel(const OsdModel&) = delete;
    OsdModel& operator=(const OsdModel&) = delete;

    std::function<void(const OsdContent&)> onShow, onUpdate, onAnnounce;
    std::function<void()> onHide;

    bool visible() const;
    bool hasPendingTimers() const;
    const OsdContent& content() const;  // valid while visible

    // First call: onShow; later while visible: onUpdate. Always cancels and re-arms both timers.
    void show(const OsdContent& next);
    // Ignored when hidden or unchanged. Otherwise stores the value, re-arms both the hide and the announce
    // timers (the indicator fades 1.5 s after the last change), then calls onUpdate.
    void update(double value);
    // Cancels both timers and marks the model hidden. onHide only if it was visible.
    void hide();

private:
    // A scheduled callback. Each arm gets a new token, so a late fire of an older arming does nothing.
    struct Timer {
        bool armed = false;
        std::uint64_t token = 0;
        OsdCancel cancel;
    };
    using Fire = void (OsdModel::*)();

    void arm(Timer& timer, std::chrono::milliseconds delay, Fire fire);
    void disarm(Timer& timer);
    void onHideTimer();
    void onAnnounceTimer();

    OsdSchedule schedule_;
    OsdContent content_;
    bool visible_ = false;
    Timer hideTimer_;
    Timer announceTimer_;
};

}  // namespace telaviva
