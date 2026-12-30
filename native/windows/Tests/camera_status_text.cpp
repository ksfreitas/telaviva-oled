#include "TestHarness.h"

#include "Platform/CameraStatusText.h"
#include "Platform/JsonCodec.h"

#include <optional>
#include <string>

using telaviva::CameraSnapshot;
using telaviva::CameraStatusText;
using telaviva::StatusKind;
using telaviva::cameraStatusText;

namespace {

// A camera snapshot with one display status and nothing else set.
CameraSnapshot cameraSnapshot(const std::string& displayStatus)
{
    CameraSnapshot value;
    value.displayStatus = displayStatus;
    return value;
}

// A camera snapshot as the core reports it in face mode: the display status, the presence and the sensor behind it.
// A null argument stands for a JSON null.
CameraSnapshot presenceSnapshot(const char* displayStatus, const char* presence, const char* presenceSensor)
{
    CameraSnapshot value;
    value.displayStatus = displayStatus;
    if (presence != nullptr) {
        value.presence = std::string(presence);
    }
    if (presenceSensor != nullptr) {
        value.presenceSensor = std::string(presenceSensor);
    }
    return value;
}

// A camera snapshot with one infrared_status value and nothing else set.
CameraSnapshot infraredSnapshot(const std::string& infraredStatus)
{
    CameraSnapshot value;
    value.infraredStatus = infraredStatus;
    return value;
}

// An optional key as text, so CHECK_EQ can print it. "none" stands for no key.
std::string keyText(const std::optional<std::string>& key)
{
    return key ? *key : std::string("none");
}

}  // namespace

// A display status without a presence result is neutral; only the attention flag differs between the rows.
TEST(camera_status_text_kind_matches_each_display_status)
{
    struct Expected {
        const char* status;
        StatusKind kind;
        bool attention;
    };
    const Expected table[] = {
        { "absent", StatusKind::Neutral, false },
        { "insufficient_light", StatusKind::Neutral, false },
        { "ready", StatusKind::Neutral, false },
        { "checking", StatusKind::Neutral, false },
        { "unknown", StatusKind::Neutral, false },
        { "disabled", StatusKind::Neutral, false },
        { "suspended", StatusKind::Neutral, false },
        { "suspended_battery", StatusKind::Neutral, false },
        { "suspended_power_unknown", StatusKind::Neutral, false },
        { "suspended_no_monitor", StatusKind::Neutral, false },
        { "suspended_display_sleep", StatusKind::Neutral, false },
        { "suspended_low_brightness", StatusKind::Neutral, false },
        // Paused because the sensor sees someone: a rest, not a problem, so no attention.
        { "suspended_sensor_present", StatusKind::Neutral, false },
        { "permission", StatusKind::Neutral, true },
        { "busy", StatusKind::Neutral, true },
        { "unavailable", StatusKind::Neutral, true },
        { "error", StatusKind::Neutral, true },
    };
    for (const Expected& row : table) {
        const CameraStatusText text = cameraStatusText(cameraSnapshot(row.status));
        CHECK_EQ(text.statusKey, std::string(row.status));
        CHECK(text.statusKind == row.kind);
        CHECK(text.attention == row.attention);
    }
}

// The camera dot is positive only while the camera reports a face; every other presence result is neutral.
TEST(camera_status_text_ok_only_while_camera_reports_a_face)
{
    struct Expected {
        const char* displayStatus;
        const char* presence;
        StatusKind kind;
    };
    const Expected table[] = {
        { "ready", "present", StatusKind::Ok },
        { "ready", "absent", StatusKind::Neutral },
        { "ready", "insufficient_light", StatusKind::Neutral },
        { "ready", nullptr, StatusKind::Neutral },
    };
    for (const Expected& row : table) {
        const CameraStatusText text = cameraStatusText(presenceSnapshot(row.displayStatus, row.presence, nullptr));
        CHECK(text.statusKind == row.kind);
    }
}

TEST(camera_status_text_falls_back_to_raw_status_then_unknown)
{
    // The raw status stands in when no display status is set.
    CameraSnapshot raw;
    raw.status = "unavailable";
    const CameraStatusText fromRaw = cameraStatusText(raw);
    CHECK_EQ(fromRaw.statusKey, std::string("unavailable"));
    CHECK(fromRaw.statusKind == StatusKind::Neutral);
    CHECK(fromRaw.attention);

    // With neither set, the line reads unknown and is neutral.
    const CameraStatusText empty = cameraStatusText(CameraSnapshot{});
    CHECK_EQ(empty.statusKey, std::string("unknown"));
    CHECK(empty.statusKind == StatusKind::Neutral);
    CHECK(!empty.attention);
}

TEST(camera_status_text_sensor_suffix_only_for_infrared_presence_while_ready)
{
    // An infrared face or absence adds the suffix while the camera is ready.
    CHECK_EQ(keyText(cameraStatusText(presenceSnapshot("ready", "present", "infrared")).sensorSuffixKey),
        std::string("cameraSensor.infrared"));
    CHECK_EQ(keyText(cameraStatusText(presenceSnapshot("ready", "absent", "infrared")).sensorSuffixKey),
        std::string("cameraSensor.infrared"));

    // The suffix changes neither the status key nor the color of the camera line, which stays positive for the face.
    const CameraStatusText withSuffix = cameraStatusText(presenceSnapshot("ready", "present", "infrared"));
    CHECK_EQ(withSuffix.statusKey, std::string("ready"));
    CHECK(withSuffix.statusKind == StatusKind::Ok);
    CHECK(!withSuffix.attention);

    // A color presence gets no suffix, for face or absence alike.
    CHECK_EQ(keyText(cameraStatusText(presenceSnapshot("ready", "present", "color")).sensorSuffixKey),
        std::string("none"));
    CHECK_EQ(keyText(cameraStatusText(presenceSnapshot("ready", "absent", "color")).sensorSuffixKey),
        std::string("none"));

    // A presence with no sensor name gets no suffix.
    CHECK_EQ(keyText(cameraStatusText(presenceSnapshot("ready", "present", nullptr)).sensorSuffixKey),
        std::string("none"));

    // No presence result gets no suffix. The core sends a null presence outside face mode, and a null sensor with it.
    CHECK_EQ(keyText(cameraStatusText(presenceSnapshot("ready", nullptr, nullptr)).sensorSuffixKey),
        std::string("none"));

    // A light-only snapshot reports insufficient light, which is not a face or absence, so it gets no suffix.
    CHECK_EQ(keyText(cameraStatusText(presenceSnapshot("insufficient_light", "insufficient_light", nullptr))
                         .sensorSuffixKey),
        std::string("none"));

    // A presence left over from an earlier sample is not shown while the camera is not ready, so it gets no suffix.
    CHECK_EQ(keyText(cameraStatusText(presenceSnapshot("checking", "present", "infrared")).sensorSuffixKey),
        std::string("none"));
    CHECK_EQ(keyText(cameraStatusText(presenceSnapshot("suspended_battery", "absent", "infrared")).sensorSuffixKey),
        std::string("none"));
    CHECK_EQ(keyText(cameraStatusText(presenceSnapshot("busy", "present", "infrared")).sensorSuffixKey),
        std::string("none"));
}

TEST(camera_status_text_infrared_key_and_kind_for_each_status)
{
    struct Expected {
        const char* status;
        const char* key;
        StatusKind kind;
    };
    const Expected table[] = {
        { "ready", "infraredStatus.ready", StatusKind::Neutral },
        { "active", "infraredStatus.active", StatusKind::Ok },
        { "unusable", "infraredStatus.unusable", StatusKind::Warning },
        { "permission", "infraredStatus.permission", StatusKind::Warning },
        { "busy", "infraredStatus.busy", StatusKind::Warning },
        { "unsupported", "infraredStatus.unsupported", StatusKind::Warning },
        { "error", "infraredStatus.error", StatusKind::Warning },
    };
    for (const Expected& row : table) {
        const CameraStatusText text = cameraStatusText(infraredSnapshot(row.status));
        CHECK_EQ(keyText(text.infraredKey), std::string(row.key));
        CHECK(text.infraredKind == row.kind);
    }
}

TEST(camera_status_text_infrared_hidden_for_none_and_off)
{
    // The infrared line is hidden for both values, so it has no key.
    const CameraStatusText none = cameraStatusText(infraredSnapshot("none"));
    CHECK_EQ(keyText(none.infraredKey), std::string("none"));
    CHECK(none.infraredKind == StatusKind::Neutral);

    const CameraStatusText off = cameraStatusText(infraredSnapshot("off"));
    CHECK_EQ(keyText(off.infraredKey), std::string("none"));
    CHECK(off.infraredKind == StatusKind::Neutral);
}
