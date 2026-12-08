#pragma once
// Bounded retry schedule for a monitor whose initial brightness read failed. The schedule matches the
// macOS BrightnessRecoveryPolicy: the next attempt comes after 2, 5, 10, 30 and 60 seconds, then nullopt
// until reset(). Header only, with no Win32 or WinRT includes, so a test can use it alone (ADR 0044).
// The caller owns the timer.
#include <array>
#include <chrono>
#include <cstddef>
#include <optional>

namespace telaviva {

class BrightnessRecoveryPolicy {
public:
    // Delay before the next attempt, or nullopt once the five delays are used up.
    std::optional<std::chrono::seconds> nextDelay()
    {
        if (attempt_ >= kDelays.size()) {
            return std::nullopt;
        }
        return kDelays[attempt_++];
    }

    // Restores the full budget, so the next failed read gets the whole schedule again.
    void reset() { attempt_ = 0; }

private:
    static constexpr std::array<std::chrono::seconds, 5> kDelays{
        std::chrono::seconds{2}, std::chrono::seconds{5}, std::chrono::seconds{10}, std::chrono::seconds{30},
        std::chrono::seconds{60}};

    std::size_t attempt_ = 0;
};

}  // namespace telaviva
