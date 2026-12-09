#include "TestHarness.h"

#include "Platform/BrightnessRecoveryController.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vector>

using telaviva::BrightnessRecoveryController;

namespace {

// The controller runs against fakes. The timer and the refresh are only recorded, so each test decides when a tick
// fires and when a refresh pass ends, the way the host does on the UI thread.
struct Harness {
    std::vector<long long> startedMs;               // delay of each startTimer call, in milliseconds
    std::vector<std::uint64_t> startedGenerations;  // generation() when each timer started
    bool timerArmed = false;                        // the one-shot timer runs and has not fired
    int stopCount = 0;
    int refreshCount = 0;
    bool pending = false;
    std::vector<std::string> logs;
    std::unique_ptr<BrightnessRecoveryController> controller;

    // The controller is built in the body, not in an initializer list, so the lambdas capture this without a warning.
    Harness()
    {
        BrightnessRecoveryController::Callbacks callbacks;
        callbacks.startTimer = [this](std::chrono::milliseconds delay) {
            startedMs.push_back(static_cast<long long>(delay.count()));
            startedGenerations.push_back(controller->generation());
            timerArmed = true;
        };
        callbacks.stopTimer = [this] {
            ++stopCount;
            timerArmed = false;
        };
        callbacks.hasPending = [this] { return pending; };
        callbacks.refresh = [this] { ++refreshCount; };
        callbacks.log = [this](const std::string& event) { logs.push_back(event); };
        controller = std::make_unique<BrightnessRecoveryController>(std::move(callbacks));
    }
};

// Fires the armed timer the way the host's one-shot timer does: the tick carries the generation captured when the
// timer started. Returns false when no timer is armed.
bool fireTimer(Harness& h)
{
    if (!h.timerArmed || h.startedGenerations.empty()) {
        return false;
    }
    h.timerArmed = false;
    h.controller->onTimerTick(h.startedGenerations.back());
    return true;
}

// One attempt as the host runs it: the timer fires and the refresh pass then ends. Returns false when no timer is armed.
bool runAttempt(Harness& h)
{
    if (!fireTimer(h)) {
        return false;
    }
    h.controller->onRefreshDone();
    return true;
}

// Runs attempts until no timer is armed any more, which happens once the schedule is spent.
void runUntilExhausted(Harness& h)
{
    while (runAttempt(h)) {
    }
}

std::size_t countLogs(const Harness& h, const std::string& event)
{
    std::size_t count = 0;
    for (const std::string& line : h.logs) {
        if (line == event) {
            ++count;
        }
    }
    return count;
}

}  // namespace

TEST(brightness_recovery_controller_reset_arms_at_once_when_pending)
{
    Harness h;
    h.pending = true;
    h.controller->reset();
    CHECK_EQ(h.startedMs.size(), std::size_t(1));
    if (h.startedMs.size() == 1) {
        CHECK_EQ(h.startedMs[0], 2000LL);
    }
    CHECK_EQ(countLogs(h, "brightness_recovery_attempt"), std::size_t(1));
    CHECK_EQ(h.refreshCount, 0);
}

TEST(brightness_recovery_controller_reset_does_not_arm_when_nothing_pending)
{
    Harness h;
    h.pending = false;
    h.controller->reset();
    h.controller->onRefreshDone();
    CHECK(h.startedMs.empty());
    CHECK(h.logs.empty());
    CHECK_EQ(h.stopCount, 1);
}

TEST(brightness_recovery_controller_refresh_done_does_nothing_when_nothing_pending)
{
    Harness h;
    h.pending = false;
    h.controller->onRefreshDone();
    CHECK(h.startedMs.empty());
    CHECK(h.logs.empty());
}

TEST(brightness_recovery_controller_tick_does_not_reset_the_budget)
{
    Harness h;
    h.pending = true;
    h.controller->reset();
    CHECK(fireTimer(h));
    h.controller->onRefreshDone();
    CHECK(fireTimer(h));
    h.controller->onRefreshDone();

    CHECK_EQ(h.refreshCount, 2);
    CHECK_EQ(h.startedMs.size(), std::size_t(3));
    if (h.startedMs.size() == 3) {
        CHECK_EQ(h.startedMs[0], 2000LL);
        CHECK_EQ(h.startedMs[1], 5000LL);
        CHECK_EQ(h.startedMs[2], 10000LL);
    }
}

TEST(brightness_recovery_controller_reset_restores_the_schedule)
{
    Harness h;
    h.pending = true;
    h.controller->reset();
    runUntilExhausted(h);
    CHECK_EQ(h.startedMs.size(), std::size_t(5));

    h.controller->reset();
    CHECK_EQ(h.startedMs.size(), std::size_t(6));
    if (h.startedMs.size() == 6) {
        CHECK_EQ(h.startedMs[5], 2000LL);
    }

    runUntilExhausted(h);
    CHECK_EQ(h.startedMs.size(), std::size_t(10));
    if (h.startedMs.size() == 10) {
        CHECK_EQ(h.startedMs[9], 60000LL);
    }
}

TEST(brightness_recovery_controller_gave_up_is_logged_once_until_reset)
{
    Harness h;
    h.pending = true;
    h.controller->reset();
    runUntilExhausted(h);
    h.controller->onRefreshDone();
    h.controller->onRefreshDone();
    CHECK_EQ(countLogs(h, "brightness_recovery_gave_up"), std::size_t(1));
    CHECK_EQ(countLogs(h, "brightness_recovery_attempt"), std::size_t(5));

    h.controller->reset();
    runUntilExhausted(h);
    h.controller->onRefreshDone();
    CHECK_EQ(countLogs(h, "brightness_recovery_gave_up"), std::size_t(2));
}

TEST(brightness_recovery_controller_stale_generation_tick_does_nothing)
{
    Harness h;
    h.pending = true;
    h.controller->reset();
    const std::uint64_t firstGeneration = h.controller->generation();
    h.controller->reset();
    CHECK(h.controller->generation() != firstGeneration);

    h.controller->onTimerTick(firstGeneration);
    CHECK_EQ(h.refreshCount, 0);
    CHECK_EQ(h.startedMs.size(), std::size_t(2));

    // The timer armed by the second reset is still current and fires normally.
    CHECK(fireTimer(h));
    CHECK_EQ(h.refreshCount, 1);
}

TEST(brightness_recovery_controller_reset_while_armed_restarts_the_first_delay)
{
    Harness h;
    h.pending = true;
    h.controller->reset();
    h.controller->reset();
    CHECK_EQ(h.startedMs.size(), std::size_t(2));
    CHECK_EQ(h.stopCount, 2);
    if (h.startedMs.size() == 2) {
        CHECK_EQ(h.startedMs[1], 2000LL);
    }
}

TEST(brightness_recovery_controller_delay_is_measured_from_refresh_done)
{
    Harness h;
    h.pending = true;
    h.controller->reset();
    CHECK(fireTimer(h));
    // The tick starts the refresh but not the next attempt; only the end of that refresh arms it.
    CHECK_EQ(h.startedMs.size(), std::size_t(1));
    h.controller->onRefreshDone();
    CHECK_EQ(h.startedMs.size(), std::size_t(2));
    if (h.startedMs.size() == 2) {
        CHECK_EQ(h.startedMs[1], 5000LL);
    }

    // A refresh that ends while a timer is armed (a topology change, say) starts nothing and uses no budget.
    h.controller->onRefreshDone();
    CHECK_EQ(h.startedMs.size(), std::size_t(2));
    CHECK(fireTimer(h));
    h.controller->onRefreshDone();
    CHECK_EQ(h.startedMs.size(), std::size_t(3));
    if (h.startedMs.size() == 3) {
        CHECK_EQ(h.startedMs[2], 10000LL);
    }
}

TEST(brightness_recovery_controller_stop_ends_the_chain)
{
    Harness h;
    h.pending = true;
    h.controller->reset();
    const std::uint64_t armedGeneration = h.controller->generation();
    h.controller->stop();
    CHECK_EQ(h.stopCount, 2);

    h.controller->onTimerTick(armedGeneration);
    h.controller->onRefreshDone();
    h.controller->reset();
    CHECK_EQ(h.refreshCount, 0);
    CHECK_EQ(h.startedMs.size(), std::size_t(1));
}
