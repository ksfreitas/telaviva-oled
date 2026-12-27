#pragma once
// Timing of the flyout's show and hide fade. Pure arithmetic with no OS headers: the caller
// passes the time in milliseconds of a monotonic clock and applies the alpha to the window.
#include <cmath>
#include <cstdint>

namespace telaviva {

// Linear opacity fade. Every run starts at the current opacity, so a show requested during a fade
// out (or the reverse) continues without a jump, and it lasts in proportion to the distance left.
class PopupFade {
public:
    static constexpr std::int64_t kInMs = 150;
    static constexpr std::int64_t kOutMs = 100;

    // Stops any run and holds the opacity, from 0.0 (invisible) to 1.0 (opaque).
    void reset(double opacity)
    {
        from_ = opacity;
        to_ = opacity;
        active_ = false;
    }

    void startIn(std::int64_t nowMs) { start(1.0, kInMs, nowMs); }

    void startOut(std::int64_t nowMs) { start(0.0, kOutMs, nowMs); }

    bool active() const { return active_; }

    // Opacity at nowMs. A finished run, or an idle object, holds its end value.
    double opacityAt(std::int64_t nowMs) const
    {
        if (!active_) {
            return to_;
        }
        const std::int64_t elapsed = nowMs - startMs_;
        if (elapsed >= durationMs_) {
            return to_;
        }
        if (elapsed <= 0) {
            return from_;
        }
        // Here 0 < elapsed < durationMs_, so the division is safe.
        return from_ + (to_ - from_) * (static_cast<double>(elapsed) / static_cast<double>(durationMs_));
    }

    // Window alpha at nowMs. The run ends on the first call at or after its end.
    std::uint8_t alpha(std::int64_t nowMs)
    {
        const double opacity = opacityAt(nowMs);
        if (active_ && nowMs - startMs_ >= durationMs_) {
            active_ = false;
        }
        return static_cast<std::uint8_t>(std::lround(opacity * 255.0));
    }

private:
    void start(double to, std::int64_t fullMs, std::int64_t nowMs)
    {
        const double from = opacityAt(nowMs);
        durationMs_ = std::llround(static_cast<double>(fullMs) * std::abs(to - from));
        from_ = from;
        to_ = to;
        startMs_ = nowMs;
        active_ = true;
    }

    double from_ = 1.0;
    double to_ = 1.0;
    std::int64_t startMs_ = 0;
    std::int64_t durationMs_ = 0;
    bool active_ = false;
};

}  // namespace telaviva
