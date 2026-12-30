#include "TestHarness.h"

#include "Platform/SensorStatusText.h"

#include <string>

using telaviva::PresenceSnapshot;
using telaviva::PresenceSource;

namespace {

// A presence block with a state and a problem, as the core reports them. An empty problem stands for null.
PresenceSnapshot presenceWith(PresenceSource source, const char* state, const char* problem = "")
{
    PresenceSnapshot value;
    value.source = source;
    value.state = state;
    value.problem = problem;
    return value;
}

}  // namespace

// The monitor card caption: laptop following, sensor following and the sensor fallback each have one; other states have none.
TEST(sensor_status_text_follow_caption_for_each_state)
{
    struct Expected {
        const char* followActive;
        const char* sensorFollow;
        const char* key;
    };
    const Expected table[] = {
        { "sensor", "following", "flyout.followsSensor" },
        { "sensor", "held", "flyout.sensorHeld" },
        { "none", "held", "flyout.sensorHeld" },
        { "sensor", "waiting", "flyout.sensorWaiting" },
        { "none", "waiting", "flyout.sensorWaiting" },
        { "laptop", "fallback", "flyout.sensorFallbackLaptop" },
        { "none", "fallback", "flyout.sensorFallbackManual" },
        { "sensor", "fallback", "flyout.sensorFallbackManual" },
        { "laptop", "off", "flyout.followsLaptop" },
        { "laptop", "not_configured", "flyout.followsLaptop" },
        { "laptop", "calibrating", "flyout.followsLaptop" },
        { "none", "off", "" },
        { "none", "not_configured", "" },
        { "none", "calibrating", "" },
        { "sensor", "calibrating", "" },
        // Following needs the sensor to be the active source, as the core reports it.
        { "none", "following", "" },
    };
    for (const Expected& row : table) {
        CHECK_EQ(telaviva::followSubtitleKey(row.followActive, row.sensorFollow), std::string(row.key));
    }
}

// The header line for a sensor source: one key per state, and the unknown state names the problem when there is one.
TEST(sensor_status_text_presence_key_for_each_state)
{
    struct Expected {
        const char* state;
        const char* key;
    };
    const Expected table[] = {
        { "present", "flyout.presence.detected" },
        { "absent", "flyout.presence.absent" },
        { "waiting", "flyout.presence.waiting" },
        { "off", "flyout.presence.off" },
        { "unknown", "flyout.presence.unknown" },
    };
    for (const Expected& row : table) {
        const PresenceSnapshot value = presenceWith(PresenceSource::Sensor, row.state);
        CHECK_EQ(telaviva::sensorPresenceKey(value), std::string(row.key));
    }
}

TEST(sensor_status_text_presence_key_names_each_problem_while_unknown)
{
    struct Expected {
        const char* problem;
        const char* key;
    };
    const Expected table[] = {
        { "no_sensor", "flyout.presence.noSensor" },
        { "server_disconnected", "flyout.presence.serverDisconnected" },
        { "sensor_offline", "flyout.presence.sensorOffline" },
        { "sensor_waiting", "flyout.presence.sensorWaiting" },
        { "sensor_invalid", "flyout.presence.sensorInvalid" },
        // A problem this build does not name reads as plain unknown.
        { "future_problem", "flyout.presence.unknown" },
    };
    for (const Expected& row : table) {
        const PresenceSnapshot value = presenceWith(PresenceSource::Sensor, "unknown", row.problem);
        CHECK_EQ(telaviva::sensorPresenceKey(value), std::string(row.key));
    }
}

// The problem line of camera_and_sensor, and the attention dot. Waiting for the sensor is a problem that is shown but
// does not ask for attention; a problem this build does not name shows nothing and asks for nothing.
TEST(sensor_status_text_problem_line_and_attention)
{
    struct Expected {
        const char* problem;
        const char* key;
        bool attention;
    };
    const Expected table[] = {
        { "", "", false },
        { "sensor_waiting", "flyout.presence.sensorWaiting", false },
        { "no_sensor", "flyout.presence.noSensor", true },
        { "server_disconnected", "flyout.presence.serverDisconnected", true },
        { "sensor_offline", "flyout.presence.sensorOffline", true },
        { "sensor_invalid", "flyout.presence.sensorInvalid", true },
        { "future_problem", "", false },
    };
    for (const Expected& row : table) {
        const PresenceSnapshot value = presenceWith(PresenceSource::CameraAndSensor, "unknown", row.problem);
        CHECK_EQ(telaviva::presenceProblemKey(value), std::string(row.key));
        CHECK(telaviva::presenceNeedsAttention(value) == row.attention);
    }
}

// The keep-awake wait text names the source: the camera keeps its own text, the sensor and the pair get theirs.
TEST(sensor_status_text_keep_awake_awaiting_key_names_the_source)
{
    CHECK_EQ(telaviva::keepAwakeAwaitingKey(PresenceSource::Camera), std::string("keepAwake.status.awaiting"));
    CHECK_EQ(telaviva::keepAwakeAwaitingKey(PresenceSource::Sensor), std::string("keepAwake.status.awaitingSensor"));
    CHECK_EQ(telaviva::keepAwakeAwaitingKey(PresenceSource::CameraAndSensor),
        std::string("keepAwake.status.awaitingBoth"));
}
