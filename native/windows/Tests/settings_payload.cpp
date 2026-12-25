// Tests for the settings draft, its range clamping and the update_settings payloads.
// Payloads are checked after dropping whitespace, and member names are read by depth,
// so the tests do not depend on key order inside the settings object.
#include <windows.h>

#include "TestHarness.h"
#include "Platform/JsonCodec.h"
#include "Platform/SettingsModel.h"

#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

// Removes whitespace outside string literals so checks ignore formatting.
std::string compact(const std::string& json)
{
    std::string out;
    bool inString = false;
    bool escaped = false;
    for (const char c : json) {
        if (inString) {
            out.push_back(c);
            if (escaped) {
                escaped = false;
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                inString = false;
            }
        } else if (c == '"') {
            inString = true;
            out.push_back(c);
        } else if (!std::isspace(static_cast<unsigned char>(c))) {
            out.push_back(c);
        }
    }
    return out;
}

bool contains(const std::string& json, const std::string& fragment)
{
    return compact(json).find(fragment) != std::string::npos;
}

bool nearly(double a, double b)
{
    return std::fabs(a - b) < 1e-9;
}

// Returns the member names whose object (or array) nesting is depth levels deep.
// The root object is depth 1, so the settings members are at depth 2.
std::vector<std::string> keysAtDepth(const std::string& json, int depth)
{
    std::vector<std::string> keys;
    const std::string text = compact(json);
    int level = 0;
    bool inString = false;
    bool escaped = false;
    std::string current;
    for (std::size_t i = 0; i < text.size(); ++i) {
        const char c = text[i];
        if (inString) {
            if (escaped) {
                escaped = false;
                current.push_back(c);
            } else if (c == '\\') {
                escaped = true;
            } else if (c == '"') {
                inString = false;
                // A string followed by ':' at the wanted depth is a member name.
                if (level == depth && i + 1 < text.size() && text[i + 1] == ':') {
                    keys.push_back(current);
                }
                current.clear();
            } else {
                current.push_back(c);
            }
            continue;
        }
        if (c == '"') {
            inString = true;
        } else if (c == '{' || c == '[') {
            ++level;
        } else if (c == '}' || c == ']') {
            --level;
        }
    }
    return keys;
}

// Returns the text of a scalar member value, such as 5, true or "auto" with its quotes.
// Only valid for scalars, because the value ends at the next comma or closing bracket.
std::string scalarOf(const std::string& json, const std::string& key)
{
    const std::string text = compact(json);
    const std::string needle = "\"" + key + "\":";
    const std::size_t pos = text.find(needle);
    if (pos == std::string::npos) {
        return "<missing>";
    }
    const std::size_t start = pos + needle.size();
    const std::size_t end = text.find_first_of(",}]", start);
    return text.substr(start, end - start);
}

std::string scalarFor(const telaviva::SettingsDraft& draft, const std::string& key)
{
    return scalarOf(telaviva::buildSettingsPayload(draft), key);
}

// Fixtures were first captured from the real core DLL and then adjusted by hand, so they are
// test data, not a byte-for-byte capture. TELAVIVA_TEST_FIXTURES, when set, names the directory;
// otherwise it is resolved from the exe location.
std::filesystem::path fixturesDirectory()
{
    char* override = nullptr;
    size_t length = 0;
    if (_dupenv_s(&override, &length, "TELAVIVA_TEST_FIXTURES") == 0 && override != nullptr) {
        const std::filesystem::path dir(override);
        std::free(override);
        return dir;
    }
    std::wstring buffer(32768, L'\0');
    buffer.resize(GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size())));
    return std::filesystem::path(buffer).parent_path() / L".." / L".." / L".." / L"Tests" / L"fixtures";
}

std::string readFixture(const char* name)
{
    std::ifstream in(fixturesDirectory() / name, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    return text.str();
}

// Parse failures are reported as a failed check so the run continues.
telaviva::Snapshot parseFixture(const char* name)
{
    try {
        return telaviva::parseSnapshot(readFixture(name));
    } catch (const std::exception& error) {
        std::printf("%s: %s\n", name, error.what());
        CHECK(false);
        return telaviva::Snapshot{};
    }
}

const std::set<std::string> kSettingsKeys = {
    "locale",
    "presence_sampling_interval_s",
    "return_sampling_interval_s",
    "suspend_presence_on_battery",
    "presence_protection_enabled",
    "presence_min_brightness_percent",
    "always_on_camera",
    "screensaver_protection_enabled",
    "keep_awake_with_presence",
    "launch_at_login",
    "hardware_keys_enabled",
    "osd_brightness_enabled",
    "osd_volume_enabled",
    "brightness_key_step",
    "volume_key_step",
    "screensaver_targets",
    "ambient_follow_enabled",
    "protection_disabled",
    "inference_device",
    "builtin_auto_brightness_off_on_protection",
    "presence_min_brightness_by_display",
    "lock_on_absence",
    "lock_delay_s",
    "absence_action",
    "infrared_presence",
    "face_confidence_percent",
};

}  // namespace

TEST(settings_payload_has_exactly_the_core_keys)
{
    const std::string json = telaviva::buildSettingsPayload(telaviva::SettingsDraft{});
    CHECK(compact(json).rfind(R"({"type":"update_settings","settings":{)", 0) == 0);

    const std::vector<std::string> root = keysAtDepth(json, 1);
    CHECK_EQ(root.size(), std::size_t{2});

    const std::vector<std::string> keys = keysAtDepth(json, 2);
    CHECK_EQ(keys.size(), std::size_t{26});
    const std::set<std::string> actual(keys.begin(), keys.end());
    CHECK(actual == kSettingsKeys);

    // The core rejects these keys in update_settings, so they must never appear.
    CHECK(!contains(json, R"("selected_camera_id")"));
    CHECK(!contains(json, R"("monitored_display_id")"));
    CHECK(!contains(json, R"("monitored_display_history")"));
    CHECK(!contains(json, R"("camera_history")"));
    CHECK(!contains(json, R"("ambient_curves")"));
    CHECK(!contains(json, R"("schema_version")"));
}

TEST(settings_payload_default_values)
{
    const telaviva::SettingsDraft draft{};
    CHECK_EQ(scalarFor(draft, "locale"), std::string(R"("auto")"));
    CHECK_EQ(scalarFor(draft, "presence_sampling_interval_s"), std::string("10"));
    CHECK_EQ(scalarFor(draft, "return_sampling_interval_s"), std::string("0.5"));
    CHECK_EQ(scalarFor(draft, "suspend_presence_on_battery"), std::string("true"));
    CHECK_EQ(scalarFor(draft, "presence_protection_enabled"), std::string("false"));
    CHECK_EQ(scalarFor(draft, "presence_min_brightness_percent"), std::string("20"));
    CHECK_EQ(scalarFor(draft, "always_on_camera"), std::string("false"));
    CHECK_EQ(scalarFor(draft, "screensaver_protection_enabled"), std::string("false"));
    CHECK_EQ(scalarFor(draft, "keep_awake_with_presence"), std::string("false"));
    CHECK_EQ(scalarFor(draft, "launch_at_login"), std::string("false"));
    CHECK_EQ(scalarFor(draft, "hardware_keys_enabled"), std::string("false"));
    CHECK_EQ(scalarFor(draft, "osd_brightness_enabled"), std::string("true"));
    CHECK_EQ(scalarFor(draft, "osd_volume_enabled"), std::string("false"));
    CHECK_EQ(scalarFor(draft, "brightness_key_step"), std::string("5"));
    CHECK_EQ(scalarFor(draft, "volume_key_step"), std::string("5"));
    CHECK_EQ(scalarFor(draft, "ambient_follow_enabled"), std::string("false"));
    CHECK_EQ(scalarFor(draft, "inference_device"), std::string(R"("auto")"));
    CHECK_EQ(scalarFor(draft, "lock_on_absence"), std::string("false"));
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("5"));
    CHECK_EQ(scalarFor(draft, "absence_action"), std::string(R"("lock")"));

    const std::string json = telaviva::buildSettingsPayload(draft);
    CHECK(contains(json, R"("screensaver_targets":{})"));
    CHECK(contains(json, R"("protection_disabled":[])"));
}

TEST(settings_payload_osd_values_are_written_back)
{
    // The Windows shell has no brightness row, so the draft values go back to the core unchanged.
    telaviva::SettingsDraft draft;
    draft.osdBrightnessEnabled = false;
    draft.osdVolumeEnabled = true;
    CHECK_EQ(scalarFor(draft, "osd_brightness_enabled"), std::string("false"));
    CHECK_EQ(scalarFor(draft, "osd_volume_enabled"), std::string("true"));
}

TEST(settings_payload_clamps_presence_interval_both_ends)
{
    telaviva::SettingsDraft draft;

    draft.presenceSamplingIntervalS = 1.0;
    CHECK_EQ(scalarFor(draft, "presence_sampling_interval_s"), std::string("5"));
    draft.presenceSamplingIntervalS = 1000.0;
    CHECK_EQ(scalarFor(draft, "presence_sampling_interval_s"), std::string("300"));
    draft.presenceSamplingIntervalS = std::numeric_limits<double>::infinity();
    CHECK_EQ(scalarFor(draft, "presence_sampling_interval_s"), std::string("300"));
    // NaN has no order, so it takes the field default (10).
    draft.presenceSamplingIntervalS = std::numeric_limits<double>::quiet_NaN();
    CHECK_EQ(scalarFor(draft, "presence_sampling_interval_s"), std::string("10"));
    draft.presenceSamplingIntervalS = 42.5;
    CHECK_EQ(scalarFor(draft, "presence_sampling_interval_s"), std::string("42.5"));
}

TEST(settings_payload_clamps_return_interval_both_ends)
{
    telaviva::SettingsDraft draft;

    draft.returnSamplingIntervalS = 0.1;
    CHECK_EQ(scalarFor(draft, "return_sampling_interval_s"), std::string("0.25"));
    draft.returnSamplingIntervalS = 50.0;
    CHECK_EQ(scalarFor(draft, "return_sampling_interval_s"), std::string("5"));
    draft.returnSamplingIntervalS = std::numeric_limits<double>::quiet_NaN();
    CHECK_EQ(scalarFor(draft, "return_sampling_interval_s"), std::string("0.5"));
    draft.returnSamplingIntervalS = 2.5;
    CHECK_EQ(scalarFor(draft, "return_sampling_interval_s"), std::string("2.5"));
}

TEST(settings_payload_clamps_min_brightness_both_ends)
{
    telaviva::SettingsDraft draft;

    draft.presenceMinBrightnessPercent = -5.0;
    CHECK_EQ(scalarFor(draft, "presence_min_brightness_percent"), std::string("1"));
    draft.presenceMinBrightnessPercent = 0.0;
    CHECK_EQ(scalarFor(draft, "presence_min_brightness_percent"), std::string("1"));
    draft.presenceMinBrightnessPercent = 100.0;
    CHECK_EQ(scalarFor(draft, "presence_min_brightness_percent"), std::string("90"));
    draft.presenceMinBrightnessPercent = std::numeric_limits<double>::quiet_NaN();
    CHECK_EQ(scalarFor(draft, "presence_min_brightness_percent"), std::string("20"));
    draft.presenceMinBrightnessPercent = 35.0;
    CHECK_EQ(scalarFor(draft, "presence_min_brightness_percent"), std::string("35"));
}

TEST(settings_payload_clamps_key_steps_both_ends)
{
    telaviva::SettingsDraft draft;

    draft.brightnessKeyStep = 0;
    CHECK_EQ(scalarFor(draft, "brightness_key_step"), std::string("1"));
    draft.brightnessKeyStep = 99;
    CHECK_EQ(scalarFor(draft, "brightness_key_step"), std::string("15"));
    draft.volumeKeyStep = -3;
    CHECK_EQ(scalarFor(draft, "volume_key_step"), std::string("1"));
    draft.volumeKeyStep = 16;
    CHECK_EQ(scalarFor(draft, "volume_key_step"), std::string("15"));
    draft.volumeKeyStep = 7;
    CHECK_EQ(scalarFor(draft, "volume_key_step"), std::string("7"));
}

TEST(settings_payload_locale_fallback)
{
    const std::vector<std::string> kept = {"auto", "en-US", "pt-BR"};
    for (const std::string& locale : kept) {
        telaviva::SettingsDraft draft;
        draft.locale = locale;
        CHECK_EQ(scalarFor(draft, "locale"), "\"" + locale + "\"");
    }

    const std::vector<std::string> replaced = {"fr-FR", "", "pt-br", "en-us", "PT-BR"};
    for (const std::string& locale : replaced) {
        telaviva::SettingsDraft draft;
        draft.locale = locale;
        CHECK_EQ(scalarFor(draft, "locale"), std::string(R"("auto")"));
    }
}

TEST(settings_payload_inference_device_clamps_to_core_grammar)
{
    const std::vector<std::string> kept = {
        "auto", "cpu", "ane", "gpu", "gpu:1002:164e:0", "gpu:10de:2684:12",
    };
    for (const std::string& device : kept) {
        telaviva::SettingsDraft draft;
        draft.inferenceDevice = device;
        CHECK_EQ(scalarFor(draft, "inference_device"), "\"" + device + "\"");
    }

    const std::vector<std::string> replaced = {
        "", "AUTO", "gpu:1:2:0", "gpu:1002:164E:0", "gpu:1002:164e:", "gpu:1002:164e:1234", "npu",
        std::string(33, 'a'),
    };
    for (const std::string& device : replaced) {
        telaviva::SettingsDraft draft;
        draft.inferenceDevice = device;
        CHECK_EQ(scalarFor(draft, "inference_device"), std::string(R"("auto")"));
    }
}

TEST(settings_payload_inference_device_written_as_string)
{
    telaviva::SettingsDraft draft;
    draft.inferenceDevice = "gpu:10de:2684:0";
    CHECK_EQ(scalarFor(draft, "inference_device"), std::string(R"("gpu:10de:2684:0")"));
}

TEST(settings_payload_inference_device_copied_from_snapshot)
{
    const telaviva::Snapshot s = telaviva::parseSnapshot(
        R"({"settings":{"inference_device":"gpu:10de:2684:0"}})");
    const telaviva::SettingsDraft draft = telaviva::draftFromSnapshotSettings(s.settings);
    CHECK_EQ(draft.inferenceDevice, std::string("gpu:10de:2684:0"));
    CHECK_EQ(scalarFor(draft, "inference_device"), std::string(R"("gpu:10de:2684:0")"));
}

TEST(settings_payload_protection_disabled_sorted_unique_and_valid)
{
    telaviva::SettingsDraft draft;
    // A set cannot hold duplicates, so the sorted order and the empty or oversized drops are what is checked.
    draft.protectionDisabled = {"win-b", "win-a", "", std::string(513, 'x'), std::string(512, 'y')};
    const std::string json = telaviva::buildSettingsPayload(draft);
    CHECK(contains(json, R"("protection_disabled":["win-a","win-b",")" + std::string(512, 'y') + R"("])"));
    CHECK(!contains(json, std::string(513, 'x')));
}

TEST(settings_payload_protection_disabled_caps_at_core_limit)
{
    telaviva::SettingsDraft draft;
    for (int i = 0; i < 130; ++i) {
        char id[16];
        std::snprintf(id, sizeof id, "win-%03d", i);
        draft.protectionDisabled.insert(std::string(id));
    }
    const std::string json = telaviva::buildSettingsPayload(draft);
    // The sorted first 128 end at win-127; win-128 and win-129 are dropped.
    CHECK(contains(json, R"("win-127"])"));
    CHECK(!contains(json, R"("win-128")"));
}

TEST(settings_payload_screensaver_targets_clamp_and_validate)
{
    telaviva::SettingsDraft draft;
    const std::string longKey(512, 'k');
    draft.screensaverTargets = {
        {"win-a", -5.0},
        {"win-b", 150.0},
        {"win-c", std::numeric_limits<double>::quiet_NaN()},
        {"win-d", 42.5},
        {"", 40.0},
        {longKey, 10.0},
        {std::string(513, 'x'), 10.0},
    };
    const std::string json = telaviva::buildSettingsPayload(draft);
    // std::map keeps the keys sorted, and 'k' sorts before 'w'.
    CHECK(contains(json, R"("screensaver_targets":{")" + longKey +
                             R"(":10,"win-a":0,"win-b":100,"win-d":42.5})"));
    CHECK(!contains(json, "win-c"));
    CHECK(!contains(json, std::string(513, 'x')));
}

TEST(settings_payload_camera_escapes_quotes_and_backslashes)
{
    const std::string id = std::string("cam\"era\\one");
    const std::string json = telaviva::buildSelectCameraPayload(std::optional<std::string>{id});
    // Kept out of the macro: MSVC mis-stringizes backslashes in raw literals inside CHECK_EQ.
    const std::string expected = R"({"type":"update_settings","settings":{"selected_camera_id":"cam\"era\\one"}})";
    CHECK_EQ(compact(json), expected);
    CHECK_EQ(keysAtDepth(json, 2).size(), std::size_t{1});
}

TEST(settings_payload_camera_null_and_length_limits)
{
    CHECK_EQ(compact(telaviva::buildSelectCameraPayload(std::nullopt)),
             std::string(R"({"type":"update_settings","settings":{"selected_camera_id":null}})"));
    CHECK_EQ(compact(telaviva::buildSelectCameraPayload(std::optional<std::string>{""})),
             std::string(R"({"type":"update_settings","settings":{"selected_camera_id":null}})"));
    CHECK_EQ(compact(telaviva::buildSelectCameraPayload(std::optional<std::string>{std::string(513, 'x')})),
             std::string(R"({"type":"update_settings","settings":{"selected_camera_id":null}})"));

    const std::string longest(512, 'x');
    CHECK(contains(telaviva::buildSelectCameraPayload(std::optional<std::string>{longest}),
                   R"("selected_camera_id":")" + longest + R"("})"));
}

TEST(settings_payload_monitored_display_escapes_quotes_and_backslashes)
{
    const std::string id = std::string("mon\"itor\\one");
    const std::string json = telaviva::buildSelectMonitoredDisplayPayload(std::optional<std::string>{id});
    // Kept out of the macro: MSVC mis-stringizes backslashes in raw literals inside CHECK_EQ.
    const std::string expected = R"({"type":"update_settings","settings":{"monitored_display_id":"mon\"itor\\one"}})";
    CHECK_EQ(compact(json), expected);
    CHECK_EQ(keysAtDepth(json, 2).size(), std::size_t{1});
}

TEST(settings_payload_monitored_display_null_length_and_builtin)
{
    // nullopt is Automatic, and the core reads it as null.
    CHECK_EQ(compact(telaviva::buildSelectMonitoredDisplayPayload(std::nullopt)),
             std::string(R"({"type":"update_settings","settings":{"monitored_display_id":null}})"));
    CHECK_EQ(compact(telaviva::buildSelectMonitoredDisplayPayload(std::optional<std::string>{""})),
             std::string(R"({"type":"update_settings","settings":{"monitored_display_id":null}})"));
    CHECK_EQ(compact(telaviva::buildSelectMonitoredDisplayPayload(std::optional<std::string>{std::string(513, 'x')})),
             std::string(R"({"type":"update_settings","settings":{"monitored_display_id":null}})"));

    const std::string longest(512, 'x');
    CHECK(contains(telaviva::buildSelectMonitoredDisplayPayload(std::optional<std::string>{longest}),
                   R"("monitored_display_id":")" + longest + R"("})"));

    // The reserved built-in id is a valid choice.
    CHECK_EQ(compact(telaviva::buildSelectMonitoredDisplayPayload(std::optional<std::string>{"builtin"})),
             std::string(R"({"type":"update_settings","settings":{"monitored_display_id":"builtin"}})"));
}

TEST(settings_payload_round_trip_basic_fixture_gives_defaults)
{
    const telaviva::Snapshot s = parseFixture("snapshot-basic.json");
    const std::string fromFixture = telaviva::buildSettingsPayload(telaviva::draftFromSnapshotSettings(s.settings));
    CHECK_EQ(fromFixture, telaviva::buildSettingsPayload(telaviva::SettingsDraft{}));
}

TEST(settings_payload_round_trip_action_fixture_gives_defaults)
{
    const telaviva::Snapshot s = parseFixture("snapshot-with-action.json");
    const std::string fromFixture = telaviva::buildSettingsPayload(telaviva::draftFromSnapshotSettings(s.settings));
    CHECK_EQ(fromFixture, telaviva::buildSettingsPayload(telaviva::SettingsDraft{}));
}

TEST(settings_payload_round_trip_non_default_values)
{
    // Covers the parser fields added for the draft, not only the fixture defaults.
    const std::string snapshot = R"({"settings":{"locale":"pt-BR","presence_sampling_interval_s":30,)"
                                 R"("return_sampling_interval_s":2.5,"suspend_presence_on_battery":false,)"
                                 R"("presence_protection_enabled":true,"presence_min_brightness_percent":35,)"
                                 R"("always_on_camera":false,"screensaver_protection_enabled":true,)"
                                 R"("keep_awake_with_presence":true,)"
                                 R"("launch_at_login":true,"hardware_keys_enabled":true,)"
                                 R"("brightness_key_step":3,"volume_key_step":7,)"
                                 R"("screensaver_targets":{"win-a":25},"ambient_follow_enabled":true,)"
                                 R"("protection_disabled":["win-b"],)"
                                 R"("lock_on_absence":true,"lock_delay_s":10}})";
    const telaviva::Snapshot s = telaviva::parseSnapshot(snapshot);
    const std::string json = telaviva::buildSettingsPayload(telaviva::draftFromSnapshotSettings(s.settings));
    // Checked key by key, so the order of members in the payload does not matter.
    CHECK_EQ(scalarOf(json, "locale"), std::string(R"("pt-BR")"));
    CHECK_EQ(scalarOf(json, "presence_sampling_interval_s"), std::string("30"));
    CHECK_EQ(scalarOf(json, "return_sampling_interval_s"), std::string("2.5"));
    CHECK_EQ(scalarOf(json, "suspend_presence_on_battery"), std::string("false"));
    CHECK_EQ(scalarOf(json, "presence_protection_enabled"), std::string("true"));
    CHECK_EQ(scalarOf(json, "presence_min_brightness_percent"), std::string("35"));
    CHECK_EQ(scalarOf(json, "always_on_camera"), std::string("false"));
    CHECK_EQ(scalarOf(json, "screensaver_protection_enabled"), std::string("true"));
    CHECK_EQ(scalarOf(json, "keep_awake_with_presence"), std::string("true"));
    CHECK_EQ(scalarOf(json, "launch_at_login"), std::string("true"));
    CHECK_EQ(scalarOf(json, "hardware_keys_enabled"), std::string("true"));
    CHECK_EQ(scalarOf(json, "osd_brightness_enabled"), std::string("true"));
    CHECK_EQ(scalarOf(json, "osd_volume_enabled"), std::string("false"));
    CHECK_EQ(scalarOf(json, "brightness_key_step"), std::string("3"));
    CHECK_EQ(scalarOf(json, "volume_key_step"), std::string("7"));
    CHECK_EQ(scalarOf(json, "inference_device"), std::string(R"("auto")"));
    CHECK_EQ(scalarOf(json, "ambient_follow_enabled"), std::string("true"));
    CHECK_EQ(scalarOf(json, "builtin_auto_brightness_off_on_protection"), std::string("false"));
    CHECK_EQ(scalarOf(json, "lock_on_absence"), std::string("true"));
    CHECK_EQ(scalarOf(json, "lock_delay_s"), std::string("10"));
    CHECK(contains(json, R"("screensaver_targets":{"win-a":25})"));
    CHECK(contains(json, R"("protection_disabled":["win-b"])"));
    CHECK(contains(json, R"("presence_min_brightness_by_display":{})"));
}

TEST(settings_payload_round_trip_osd_switches_survive)
{
    // The Windows shell has no OSD brightness row, so the switches must come back from the snapshot unchanged.
    const telaviva::Snapshot s = telaviva::parseSnapshot(
        R"({"settings":{"osd_brightness_enabled":false,"osd_volume_enabled":true}})");
    const telaviva::SettingsDraft draft = telaviva::draftFromSnapshotSettings(s.settings);
    CHECK(!draft.osdBrightnessEnabled);
    CHECK(draft.osdVolumeEnabled);

    const std::string json = telaviva::buildSettingsPayload(draft);
    CHECK_EQ(scalarOf(json, "osd_brightness_enabled"), std::string("false"));
    CHECK_EQ(scalarOf(json, "osd_volume_enabled"), std::string("true"));
}

TEST(settings_payload_always_on_camera_missing_key_defaults_to_false)
{
    // A settings file without the key, such as one written before the default changed, must read as false.
    const telaviva::Snapshot s = telaviva::parseSnapshot(R"({"settings":{"locale":"auto"}})");
    const telaviva::SettingsDraft draft = telaviva::draftFromSnapshotSettings(s.settings);
    CHECK(!draft.alwaysOnCamera);
}

// The non-default true is read from the snapshot and written back unchanged.
TEST(settings_payload_always_on_camera_true_survives_draft_from_snapshot)
{
    const telaviva::Snapshot s = telaviva::parseSnapshot(R"({"settings":{"always_on_camera":true}})");
    const telaviva::SettingsDraft draft = telaviva::draftFromSnapshotSettings(s.settings);
    CHECK(draft.alwaysOnCamera);
    CHECK_EQ(scalarFor(draft, "always_on_camera"), std::string("true"));
}

TEST(settings_payload_builtin_option_defaults_to_false)
{
    const telaviva::SettingsDraft draft{};
    CHECK(!draft.builtinAutoBrightnessOffOnProtection);
    CHECK(draft.presenceMinBrightnessByDisplay.empty());
    CHECK_EQ(scalarFor(draft, "builtin_auto_brightness_off_on_protection"), std::string("false"));
    CHECK(contains(telaviva::buildSettingsPayload(draft), R"("presence_min_brightness_by_display":{})"));
}

TEST(settings_payload_builtin_option_true_survives_draft_from_snapshot)
{
    // Without the copy, any other save would write false and silently turn the option off.
    const telaviva::Snapshot s = telaviva::parseSnapshot(
        R"({"settings":{"builtin_auto_brightness_off_on_protection":true}})");
    const telaviva::SettingsDraft draft = telaviva::draftFromSnapshotSettings(s.settings);
    CHECK(draft.builtinAutoBrightnessOffOnProtection);
    CHECK_EQ(scalarFor(draft, "builtin_auto_brightness_off_on_protection"), std::string("true"));
}

TEST(settings_payload_presence_by_display_copied_from_snapshot_whole)
{
    const telaviva::Snapshot s = telaviva::parseSnapshot(
        R"({"settings":{"presence_min_brightness_by_display":{"win-a":35,"win-gone":60}}})");
    const telaviva::SettingsDraft draft = telaviva::draftFromSnapshotSettings(s.settings);
    CHECK_EQ(draft.presenceMinBrightnessByDisplay.size(), std::size_t{2});
    CHECK(contains(telaviva::buildSettingsPayload(draft),
                   R"("presence_min_brightness_by_display":{"win-a":35,"win-gone":60})"));
}

TEST(settings_payload_presence_by_display_clamps_to_zero_ninety_and_keeps_disconnected)
{
    telaviva::SettingsDraft draft;
    draft.presenceMinBrightnessByDisplay = {
        {"win-a", 35.0},
        // Disconnected ids are kept, so a returning display gets its threshold back.
        {"win-gone", 60.0},
        {"builtin", 95.0},
        {"win-low", -5.0},
        {"win-nan", std::numeric_limits<double>::quiet_NaN()},
        {"", 40.0},
    };
    const std::string json = telaviva::buildSettingsPayload(draft);
    // std::map keeps the keys sorted. NaN takes the global default (20), and the empty id is dropped.
    CHECK(contains(json, R"("presence_min_brightness_by_display":)"
                         R"({"builtin":90,"win-a":35,"win-gone":60,"win-low":1,"win-nan":20})"));
    CHECK(!contains(json, R"("":40)"));
}

TEST(settings_payload_presence_by_display_boundaries_are_kept)
{
    telaviva::SettingsDraft draft;
    // A per-display value of 0 clamps to the new lower bound of 1; 90 is kept as is.
    draft.presenceMinBrightnessByDisplay = {{"win-zero", 0.0}, {"win-max", 90.0}};
    const std::string json = telaviva::buildSettingsPayload(draft);
    CHECK(contains(json, R"("presence_min_brightness_by_display":{"win-max":90,"win-zero":1})"));
}

TEST(settings_payload_keep_awake_missing_key_defaults_to_false)
{
    // A settings file without the key, such as one written before the option existed, must read as false.
    const telaviva::Snapshot s = telaviva::parseSnapshot(R"({"settings":{"locale":"auto"}})");
    const telaviva::SettingsDraft draft = telaviva::draftFromSnapshotSettings(s.settings);
    CHECK(!draft.keepAwakeWithPresence);
    CHECK_EQ(scalarFor(draft, "keep_awake_with_presence"), std::string("false"));
}

TEST(settings_payload_keep_awake_true_survives_draft_from_snapshot)
{
    const telaviva::Snapshot s = telaviva::parseSnapshot(R"({"settings":{"keep_awake_with_presence":true}})");
    const telaviva::SettingsDraft draft = telaviva::draftFromSnapshotSettings(s.settings);
    CHECK(draft.keepAwakeWithPresence);
    CHECK_EQ(scalarFor(draft, "keep_awake_with_presence"), std::string("true"));
}

TEST(settings_payload_keep_awake_toggle_changes_only_its_own_value)
{
    telaviva::SettingsDraft off;
    telaviva::SettingsDraft on;
    on.keepAwakeWithPresence = true;

    const std::string offJson = compact(telaviva::buildSettingsPayload(off));
    const std::string onJson = compact(telaviva::buildSettingsPayload(on));
    CHECK(onJson.find(R"("keep_awake_with_presence":true)") != std::string::npos);

    // Replacing the one value in the off payload must give exactly the on payload.
    std::string expected = offJson;
    const std::string from = R"("keep_awake_with_presence":false)";
    const std::size_t pos = expected.find(from);
    CHECK(pos != std::string::npos);
    if (pos != std::string::npos) {
        expected.replace(pos, from.size(), R"("keep_awake_with_presence":true)");
    }
    CHECK_EQ(onJson, expected);
}

TEST(settings_payload_lock_settings_default_off_and_five_seconds)
{
    // A settings file without the lock keys, such as one written before the feature, reads as off with 5 s.
    const telaviva::Snapshot s = telaviva::parseSnapshot(R"({"settings":{"locale":"auto"}})");
    const telaviva::SettingsDraft draft = telaviva::draftFromSnapshotSettings(s.settings);
    CHECK(!draft.lockOnAbsence);
    CHECK(nearly(draft.lockDelayS, 5.0));
    CHECK_EQ(scalarFor(draft, "lock_on_absence"), std::string("false"));
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("5"));
}

TEST(settings_payload_lock_settings_survive_draft_from_snapshot)
{
    // A full save writes the lock settings back unchanged, as the snapshot holds them.
    const telaviva::Snapshot s = telaviva::parseSnapshot(
        R"({"settings":{"lock_on_absence":true,"lock_delay_s":10}})");
    const telaviva::SettingsDraft draft = telaviva::draftFromSnapshotSettings(s.settings);
    CHECK(draft.lockOnAbsence);
    CHECK_EQ(scalarFor(draft, "lock_on_absence"), std::string("true"));
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("10"));
}

TEST(settings_payload_clamps_lock_delay_one_to_three_hundred)
{
    telaviva::SettingsDraft draft;

    draft.lockDelayS = 0.5;
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("1"));
    draft.lockDelayS = 0.0;
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("1"));
    draft.lockDelayS = 90.0;
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("90"));
    draft.lockDelayS = 300.0;
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("300"));
    draft.lockDelayS = 301.0;
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("300"));
    // NaN has no order, so it takes the field default (5).
    draft.lockDelayS = std::numeric_limits<double>::quiet_NaN();
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("5"));
    draft.lockDelayS = 10.0;
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("10"));
}

// The parser keeps a stored value outside 1 to 300; the clamp happens when the save payload is built.
TEST(settings_payload_lock_delay_from_snapshot_clamps_on_save)
{
    const telaviva::Snapshot s = telaviva::parseSnapshot(R"({"settings":{"lock_delay_s":400}})");
    const telaviva::SettingsDraft draft = telaviva::draftFromSnapshotSettings(s.settings);
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("300"));
}

TEST(settings_payload_lock_delay_boundaries)
{
    telaviva::SettingsDraft draft;
    draft.lockDelayS = 1.0;
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("1"));
    draft.lockDelayS = 300.0;
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("300"));
    draft.lockDelayS = 301.0;
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("300"));
    draft.lockDelayS = -5.0;
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("1"));
    draft.lockDelayS = std::numeric_limits<double>::infinity();
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("300"));
}

// The payload carries whole seconds: the value is rounded, then clamped to 1 to 300.
TEST(settings_payload_lock_delay_written_as_whole_seconds)
{
    telaviva::SettingsDraft draft;
    draft.lockDelayS = 2.4;
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("2"));
    draft.lockDelayS = 2.5;
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("3"));
    draft.lockDelayS = 10.6;
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("11"));
    draft.lockDelayS = 0.4;
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("1"));
    draft.lockDelayS = 300.4;
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("300"));
    draft.lockDelayS = std::numeric_limits<double>::quiet_NaN();
    CHECK_EQ(scalarFor(draft, "lock_delay_s"), std::string("5"));
}

// The return interval is written exactly at its limits.
TEST(settings_payload_return_interval_exact_bounds)
{
    telaviva::SettingsDraft draft;
    draft.returnSamplingIntervalS = 0.25;
    CHECK_EQ(scalarFor(draft, "return_sampling_interval_s"), std::string("0.25"));
    draft.returnSamplingIntervalS = 5.0;
    CHECK_EQ(scalarFor(draft, "return_sampling_interval_s"), std::string("5"));

    const telaviva::Snapshot s = telaviva::parseSnapshot(
        R"({"settings":{"return_sampling_interval_s":0.25}})");
    CHECK_EQ(scalarFor(telaviva::draftFromSnapshotSettings(s.settings), "return_sampling_interval_s"),
             std::string("0.25"));
}

// The presence threshold is written exactly at its limits.
TEST(settings_payload_presence_threshold_exact_bounds)
{
    telaviva::SettingsDraft draft;
    draft.presenceMinBrightnessPercent = 1.0;
    CHECK_EQ(scalarFor(draft, "presence_min_brightness_percent"), std::string("1"));
    draft.presenceMinBrightnessPercent = 90.0;
    CHECK_EQ(scalarFor(draft, "presence_min_brightness_percent"), std::string("90"));
}

// An explicit false is written back as false, with a non-default delay kept alongside it.
TEST(settings_payload_lock_on_absence_false_round_trip)
{
    const telaviva::Snapshot s = telaviva::parseSnapshot(
        R"({"settings":{"lock_on_absence":false,"lock_delay_s":7}})");
    const telaviva::SettingsDraft draft = telaviva::draftFromSnapshotSettings(s.settings);
    CHECK(!draft.lockOnAbsence);
    const std::string json = telaviva::buildSettingsPayload(draft);
    CHECK_EQ(scalarOf(json, "lock_on_absence"), std::string("false"));
    CHECK_EQ(scalarOf(json, "lock_delay_s"), std::string("7"));
}

// The absence action is written as a string, and a draft without one defaults to lock.
TEST(settings_payload_absence_action_defaults_to_lock)
{
    const telaviva::SettingsDraft draft{};
    CHECK_EQ(draft.absenceAction, std::string("lock"));
    CHECK_EQ(scalarFor(draft, "absence_action"), std::string(R"("lock")"));

    const telaviva::Snapshot s = telaviva::parseSnapshot(R"({"settings":{"lock_on_absence":true}})");
    CHECK_EQ(scalarFor(telaviva::draftFromSnapshotSettings(s.settings), "absence_action"), std::string(R"("lock")"));
}

// An absence action other than lock or screensaver falls back to lock, as the core does on load.
TEST(settings_payload_absence_action_invalid_falls_back_to_lock)
{
    telaviva::SettingsDraft draft;
    draft.absenceAction = "shutdown";
    CHECK_EQ(scalarFor(draft, "absence_action"), std::string(R"("lock")"));
    draft.absenceAction = "";
    CHECK_EQ(scalarFor(draft, "absence_action"), std::string(R"("lock")"));
    draft.absenceAction = "Screensaver";
    CHECK_EQ(scalarFor(draft, "absence_action"), std::string(R"("lock")"));

    const telaviva::Snapshot s = telaviva::parseSnapshot(R"({"settings":{"absence_action":"bogus"}})");
    CHECK_EQ(telaviva::draftFromSnapshotSettings(s.settings).absenceAction, std::string("lock"));
}

// The screensaver action is copied from the snapshot and written back unchanged.
TEST(settings_payload_absence_action_screensaver_round_trip)
{
    const telaviva::Snapshot s = telaviva::parseSnapshot(
        R"({"settings":{"lock_on_absence":true,"absence_action":"screensaver"}})");
    const telaviva::SettingsDraft draft = telaviva::draftFromSnapshotSettings(s.settings);
    CHECK_EQ(draft.absenceAction, std::string("screensaver"));
    CHECK_EQ(scalarFor(draft, "absence_action"), std::string(R"("screensaver")"));
}

// The infrared setting is written as a Boolean and read back unchanged.
TEST(settings_payload_infrared_presence_round_trip)
{
    const telaviva::Snapshot off = telaviva::parseSnapshot(R"({"settings":{"infrared_presence":false}})");
    const telaviva::SettingsDraft offDraft = telaviva::draftFromSnapshotSettings(off.settings);
    CHECK(!offDraft.infraredPresence);
    CHECK_EQ(scalarFor(offDraft, "infrared_presence"), std::string("false"));

    const telaviva::Snapshot on = telaviva::parseSnapshot(R"({"settings":{"infrared_presence":true}})");
    const telaviva::SettingsDraft onDraft = telaviva::draftFromSnapshotSettings(on.settings);
    CHECK(onDraft.infraredPresence);
    CHECK_EQ(scalarFor(onDraft, "infrared_presence"), std::string("true"));
}

// A settings file without the key, or without a settings object, reads as on, the core's default.
TEST(settings_payload_infrared_presence_missing_key_defaults_to_true)
{
    const telaviva::SettingsDraft defaults{};
    CHECK(defaults.infraredPresence);
    CHECK_EQ(scalarFor(defaults, "infrared_presence"), std::string("true"));

    const telaviva::Snapshot noKey = telaviva::parseSnapshot(R"({"settings":{"locale":"auto"}})");
    const telaviva::SettingsDraft fromNoKey = telaviva::draftFromSnapshotSettings(noKey.settings);
    CHECK(fromNoKey.infraredPresence);
    CHECK_EQ(scalarFor(fromNoKey, "infrared_presence"), std::string("true"));

    const telaviva::Snapshot noSettings = telaviva::parseSnapshot(R"({"revision":1})");
    CHECK(telaviva::draftFromSnapshotSettings(noSettings.settings).infraredPresence);
}

// Turning the infrared setting off changes only its own value in the update_settings payload.
TEST(settings_payload_infrared_presence_toggle_changes_only_its_own_value)
{
    telaviva::SettingsDraft on;
    telaviva::SettingsDraft off;
    off.infraredPresence = false;

    const std::string onJson = compact(telaviva::buildSettingsPayload(on));
    const std::string offJson = compact(telaviva::buildSettingsPayload(off));
    CHECK(onJson.find(R"("infrared_presence":true)") != std::string::npos);
    CHECK(offJson.find(R"("infrared_presence":false)") != std::string::npos);

    // Replacing the one value in the on payload must give exactly the off payload.
    std::string expected = onJson;
    const std::string from = R"("infrared_presence":true)";
    const std::size_t pos = expected.find(from);
    CHECK(pos != std::string::npos);
    if (pos != std::string::npos) {
        expected.replace(pos, from.size(), R"("infrared_presence":false)");
    }
    CHECK_EQ(offJson, expected);
}

// The update-check preferences are not core settings, so their keys must never appear in update_settings.
TEST(settings_payload_omits_update_check_keys)
{
    const std::string json = telaviva::buildSettingsPayload(telaviva::SettingsDraft{});
    const std::vector<std::string> keys = keysAtDepth(json, 2);
    const std::set<std::string> actual(keys.begin(), keys.end());
    CHECK(actual.count("autoUpdateCheck") == 0);
    CHECK(actual.count("lastUpdateAttempt") == 0);
    CHECK(!contains(json, R"("autoUpdateCheck")"));
    CHECK(!contains(json, R"("lastUpdateAttempt")"));
}

// The face confidence is a Settings field: 50 by default, clamped to 30 to 90, written as face_confidence_percent.
TEST(settings_payload_face_confidence_default_is_fifty)
{
    const telaviva::SettingsDraft draft{};
    CHECK(nearly(draft.faceConfidencePercent, 50.0));
    CHECK_EQ(scalarFor(draft, "face_confidence_percent"), std::string("50"));
}

TEST(settings_payload_clamps_face_confidence_both_ends)
{
    telaviva::SettingsDraft draft;

    draft.faceConfidencePercent = 10.0;
    CHECK_EQ(scalarFor(draft, "face_confidence_percent"), std::string("30"));
    draft.faceConfidencePercent = 29.5;
    CHECK_EQ(scalarFor(draft, "face_confidence_percent"), std::string("30"));
    draft.faceConfidencePercent = 95.0;
    CHECK_EQ(scalarFor(draft, "face_confidence_percent"), std::string("90"));
    draft.faceConfidencePercent = std::numeric_limits<double>::infinity();
    CHECK_EQ(scalarFor(draft, "face_confidence_percent"), std::string("90"));
    // NaN has no order, so it takes the field default (50).
    draft.faceConfidencePercent = std::numeric_limits<double>::quiet_NaN();
    CHECK_EQ(scalarFor(draft, "face_confidence_percent"), std::string("50"));
    draft.faceConfidencePercent = 62.5;
    CHECK_EQ(scalarFor(draft, "face_confidence_percent"), std::string("62.5"));
}

TEST(settings_payload_face_confidence_exact_bounds_are_kept)
{
    telaviva::SettingsDraft draft;
    draft.faceConfidencePercent = 30.0;
    CHECK_EQ(scalarFor(draft, "face_confidence_percent"), std::string("30"));
    draft.faceConfidencePercent = 90.0;
    CHECK_EQ(scalarFor(draft, "face_confidence_percent"), std::string("90"));
}

TEST(settings_payload_clamp_function_handles_face_confidence)
{
    telaviva::SettingsDraft draft;
    draft.faceConfidencePercent = 120.0;
    CHECK(nearly(telaviva::clampToCoreRanges(draft).faceConfidencePercent, 90.0));
    draft.faceConfidencePercent = std::numeric_limits<double>::quiet_NaN();
    CHECK(nearly(telaviva::clampToCoreRanges(draft).faceConfidencePercent, 50.0));
}

TEST(settings_payload_face_confidence_copied_from_snapshot)
{
    const telaviva::Snapshot s = telaviva::parseSnapshot(R"({"settings":{"face_confidence_percent":62.5}})");
    const telaviva::SettingsDraft draft = telaviva::draftFromSnapshotSettings(s.settings);
    CHECK(nearly(draft.faceConfidencePercent, 62.5));
    CHECK_EQ(scalarFor(draft, "face_confidence_percent"), std::string("62.5"));
}

TEST(settings_payload_face_confidence_missing_key_defaults_to_fifty)
{
    // A settings file without the key, such as one written before the option existed, reads as 50.
    const telaviva::Snapshot s = telaviva::parseSnapshot(R"({"settings":{"locale":"auto"}})");
    const telaviva::SettingsDraft draft = telaviva::draftFromSnapshotSettings(s.settings);
    CHECK(nearly(draft.faceConfidencePercent, 50.0));
    CHECK_EQ(scalarFor(draft, "face_confidence_percent"), std::string("50"));
}

// A stored value outside 30 to 90 is clamped when the save payload is built.
TEST(settings_payload_face_confidence_from_snapshot_clamps_on_save)
{
    const telaviva::Snapshot s = telaviva::parseSnapshot(R"({"settings":{"face_confidence_percent":95}})");
    CHECK_EQ(scalarFor(telaviva::draftFromSnapshotSettings(s.settings), "face_confidence_percent"), std::string("90"));
}
