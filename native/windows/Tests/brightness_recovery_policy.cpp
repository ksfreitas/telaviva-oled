#include "TestHarness.h"

#include "Platform/BrightnessRecoveryPolicy.h"

#include <chrono>
#include <optional>

using telaviva::BrightnessRecoveryPolicy;

namespace {

// Delay in whole seconds, or -1 when the policy is spent.
long long nextDelaySeconds(BrightnessRecoveryPolicy& policy)
{
    const std::optional<std::chrono::seconds> delay = policy.nextDelay();
    return delay ? static_cast<long long>(delay->count()) : -1LL;
}

}  // namespace

TEST(brightness_recovery_policy_gives_five_delays_then_stops)
{
    BrightnessRecoveryPolicy policy;
    CHECK_EQ(nextDelaySeconds(policy), 2LL);
    CHECK_EQ(nextDelaySeconds(policy), 5LL);
    CHECK_EQ(nextDelaySeconds(policy), 10LL);
    CHECK_EQ(nextDelaySeconds(policy), 30LL);
    CHECK_EQ(nextDelaySeconds(policy), 60LL);
    CHECK_EQ(nextDelaySeconds(policy), -1LL);
    CHECK_EQ(nextDelaySeconds(policy), -1LL);
}

TEST(brightness_recovery_policy_reset_restores_the_full_schedule)
{
    BrightnessRecoveryPolicy policy;
    CHECK_EQ(nextDelaySeconds(policy), 2LL);
    CHECK_EQ(nextDelaySeconds(policy), 5LL);
    policy.reset();
    CHECK_EQ(nextDelaySeconds(policy), 2LL);
    CHECK_EQ(nextDelaySeconds(policy), 5LL);
    CHECK_EQ(nextDelaySeconds(policy), 10LL);
    CHECK_EQ(nextDelaySeconds(policy), 30LL);
    CHECK_EQ(nextDelaySeconds(policy), 60LL);
    CHECK_EQ(nextDelaySeconds(policy), -1LL);

    policy.reset();
    CHECK_EQ(nextDelaySeconds(policy), 2LL);
}
