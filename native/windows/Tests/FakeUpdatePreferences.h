#pragma once
// In-memory update preferences for the tests. setWritesFail makes every write return false and keep the stored
// value, as a registry key that refuses the write would.
#include "Platform/UpdatePreferences.h"

#include <cstdint>
#include <optional>

namespace telaviva {

class FakeUpdatePreferences final : public IUpdatePreferences {
public:
    explicit FakeUpdatePreferences(bool enabled = true, std::optional<std::int64_t> lastAttempt = std::nullopt)
        : enabled_(enabled), lastAttempt_(lastAttempt)
    {
    }

    // While true, every write returns false and leaves the stored value unchanged.
    void setWritesFail(bool fail) { writesFail_ = fail; }

    bool autoCheckEnabled() const override { return enabled_; }

    bool setAutoCheckEnabled(bool enabled) override
    {
        if (writesFail_) {
            return false;
        }
        enabled_ = enabled;
        return true;
    }

    std::optional<std::int64_t> lastAttemptUnixSeconds() const override { return lastAttempt_; }

    bool setLastAttemptUnixSeconds(std::int64_t seconds) override
    {
        if (writesFail_) {
            return false;
        }
        lastAttempt_ = seconds;
        return true;
    }

private:
    bool enabled_;
    std::optional<std::int64_t> lastAttempt_;
    bool writesFail_ = false;
};

}  // namespace telaviva
