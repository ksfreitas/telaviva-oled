// Tests for the Home Assistant sensor models: the settings.sensors object, the sensor state and browse entities
// in the snapshot, the Home Assistant step output, the editing rules and the entity ID rules.
#include <windows.h>

#include "TestHarness.h"
#include "Platform/JsonCodec.h"
#include "Platform/SensorSettings.h"
#include "Platform/SettingsModel.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

// A settings.sensors object with one numeric and one boolean sensor, a monitor whose curve reads the numeric one, and the
// camera as the presence source. The encoder writes keys in this order, so the example is also the exact expected encoding.
const char* const kContractSensors =
    R"json({"server":{"enabled":true,"url":"http://homeassistant.local:8123"},)json"
    R"json("items":[{"id":"s-1f3a","name":"Office illuminance","kind":"numeric","entity_id":"sensor.office_illuminance"},)json"
    R"json({"id":"s-88c0","name":"Desk occupancy","kind":"boolean","entity_id":"binary_sensor.desk_occupancy"}],)json"
    R"json("brightness_enabled":true,"monitors":{"win-GSM-23456-873459-1f3a9c2b":{"sensor_id":"s-1f3a","curves":{"s-1f3a":[{"value":5,"brightness":12},{"value":800,"brightness":85}]}}},)json"
    R"json("presence_source":"camera","presence_sensor_id":null,"absence_wait_s":5})json";

// The encoding of a default settings.sensors object, as the core writes it.
const char* const kDefaultSensors =
    R"json({"server":{"enabled":false,"url":""},"items":[],"brightness_enabled":false,"monitors":{},"presence_source":"camera","presence_sensor_id":null,"absence_wait_s":5})json";

bool has(const std::string& text, const std::string& fragment)
{
    return text.find(fragment) != std::string::npos;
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

// Parses a bare settings.sensors object through a full snapshot, the way the shell receives it.
telaviva::SensorSettings parsedSensors(const std::string& sensorsJson)
{
    return telaviva::parseSnapshot(std::string(R"json({"settings":{"sensors":)json") + sensorsJson + "}}")
        .settings.sensors;
}

telaviva::SensorItem makeItem(const std::string& id, const std::string& name, telaviva::SensorKind kind)
{
    telaviva::SensorItem item;
    item.id = id;
    item.name = name;
    item.kind = kind;
    item.entityId = kind == telaviva::SensorKind::Boolean ? "binary_sensor.desk_occupancy" : "sensor.office_illuminance";
    return item;
}

telaviva::SensorCurvePoint point(double value, double brightness)
{
    return telaviva::SensorCurvePoint{value, brightness};
}

// Two sensors, "s-a" numeric and "s-b" boolean.
telaviva::SensorSettings twoSensors()
{
    telaviva::SensorSettings settings;
    settings.items.push_back(makeItem("s-a", "Lux", telaviva::SensorKind::Numeric));
    settings.items.push_back(makeItem("s-b", "Desk", telaviva::SensorKind::Boolean));
    return settings;
}

}  // namespace

// Decode and encode

TEST(sensor_settings_round_trip_keeps_the_contract_example)
{
    const telaviva::Snapshot s = telaviva::parseSnapshot(std::string(R"json({"settings":{"sensors":)json") +
                                                         kContractSensors + "}}");
    CHECK_EQ(telaviva::buildSensorSettingsJson(s.settings.sensors), std::string(kContractSensors));

    const telaviva::SensorSettings& sensors = s.settings.sensors;
    CHECK(sensors.server.enabled);
    CHECK_EQ(sensors.server.url, std::string("http://homeassistant.local:8123"));
    CHECK_EQ(sensors.items.size(), std::size_t{2});
    if (sensors.items.size() == 2) {
        CHECK(sensors.items[0].kind == telaviva::SensorKind::Numeric);
        CHECK_EQ(sensors.items[0].entityId, std::string("sensor.office_illuminance"));
        CHECK(sensors.items[1].kind == telaviva::SensorKind::Boolean);
        CHECK_EQ(sensors.items[1].entityId, std::string("binary_sensor.desk_occupancy"));
    }
    CHECK(sensors.brightnessEnabled);
    CHECK_EQ(sensors.monitors.size(), std::size_t{1});
    const auto monitor = sensors.monitors.find("win-GSM-23456-873459-1f3a9c2b");
    CHECK(monitor != sensors.monitors.end());
    if (monitor != sensors.monitors.end()) {
        CHECK_EQ(monitor->second.sensorId.value_or(""), std::string("s-1f3a"));
        CHECK_EQ(monitor->second.curves.size(), std::size_t{1});
        const auto curve = monitor->second.curves.find("s-1f3a");
        CHECK(curve != monitor->second.curves.end());
        if (curve != monitor->second.curves.end()) {
            CHECK_EQ(curve->second.size(), std::size_t{2});
            if (curve->second.size() == 2) {
                CHECK(curve->second[1].value == 800.0);
                CHECK(curve->second[1].brightness == 85.0);
            }
        }
    }
    CHECK(sensors.presenceSource == telaviva::PresenceSource::Camera);
    CHECK(!sensors.presenceSensorId.has_value());
    CHECK_EQ(sensors.absenceWaitS, uint32_t{5});
}

TEST(sensor_settings_default_object_encodes_the_core_defaults)
{
    CHECK_EQ(telaviva::buildSensorSettingsJson(telaviva::SensorSettings{}), std::string(kDefaultSensors));
}

// An item is written as id, name, kind and entity_id only: no presence or absence texts, and no topic or field.
TEST(sensor_settings_items_carry_only_the_entity_id)
{
    telaviva::SensorSettings settings;
    settings.items.push_back(makeItem("s-b", "Desk", telaviva::SensorKind::Boolean));
    const std::string json = telaviva::buildSensorSettingsJson(settings);
    CHECK(has(json, R"("items":[{"id":"s-b","name":"Desk","kind":"boolean","entity_id":"binary_sensor.desk_occupancy"}])"));
    CHECK(!has(json, "present"));
    CHECK(!has(json, "absent"));
    CHECK(!has(json, "topic"));
}

// Null sensor references stay null, both the monitor's and the presence sensor's.
TEST(sensor_settings_null_sensor_ids_stay_null)
{
    telaviva::SensorSettings settings;
    settings.monitors["win-a"] = telaviva::MonitorSensorSettings{};
    CHECK_EQ(telaviva::buildSensorSettingsJson(settings),
             std::string(R"json({"server":{"enabled":false,"url":""},"items":[],"brightness_enabled":false,"monitors":{"win-a":{"sensor_id":null,"curves":{}}},"presence_source":"camera","presence_sensor_id":null,"absence_wait_s":5})json"));
}

TEST(sensor_settings_old_snapshot_without_sensors_decodes_to_defaults)
{
    // A snapshot from a core before the feature has no sensors keys at all.
    const telaviva::Snapshot s = telaviva::parseSnapshot(
        R"json({"revision":3,"settings":{"locale":"auto","presence_protection_enabled":true},"camera":{"status":"ready"}})json");
    CHECK_EQ(s.revision, uint64_t{3});
    CHECK(s.settings.presence_protection_enabled);
    CHECK_EQ(telaviva::buildSensorSettingsJson(s.settings.sensors), std::string(kDefaultSensors));
    CHECK(s.sensors.connection == telaviva::HaConnection::Disabled);
    CHECK(!s.sensors.error.has_value());
    CHECK(!s.sensors.nextTickInMs.has_value());
    CHECK(s.sensors.values.empty());
}

TEST(sensor_settings_mistyped_sensors_object_reads_as_default)
{
    CHECK_EQ(telaviva::buildSensorSettingsJson(parsedSensors(R"json("oops")json")), std::string(kDefaultSensors));
    CHECK_EQ(telaviva::buildSensorSettingsJson(parsedSensors("[]")), std::string(kDefaultSensors));
    CHECK_EQ(telaviva::buildSensorSettingsJson(parsedSensors("null")), std::string(kDefaultSensors));

    const telaviva::Snapshot s = telaviva::parseSnapshot(R"json({"sensors":"oops"})json");
    CHECK(s.sensors.values.empty());
    CHECK(s.sensors.connection == telaviva::HaConnection::Disabled);
}

// Keys that are missing inside a present object read as their defaults, field by field.
TEST(sensor_settings_partial_sensors_object_fills_missing_keys)
{
    const telaviva::SensorSettings s =
        parsedSensors(R"json({"brightness_enabled":true,"presence_source":"camera_and_sensor","absence_wait_s":30})json");
    CHECK(s.brightnessEnabled);
    CHECK(s.presenceSource == telaviva::PresenceSource::CameraAndSensor);
    CHECK(!s.presenceSensorId.has_value());
    CHECK_EQ(s.absenceWaitS, uint32_t{30});
    CHECK(!s.server.enabled);
    CHECK_EQ(s.server.url, std::string());
    CHECK(s.items.empty());
    CHECK(s.monitors.empty());
}

TEST(sensor_settings_fixtures_carry_default_sensors)
{
    for (const char* name : {"snapshot-basic.json", "snapshot-with-action.json"}) {
        const telaviva::Snapshot s = parseFixture(name);
        CHECK_EQ(telaviva::buildSensorSettingsJson(s.settings.sensors), std::string(kDefaultSensors));
        CHECK(s.sensors.connection == telaviva::HaConnection::Disabled);
        CHECK(s.sensors.values.empty());
    }
}

// Snapshot state: top-level sensors

TEST(sensor_settings_snapshot_state_parses_values)
{
    const telaviva::Snapshot s = telaviva::parseSnapshot(
        R"json({"sensors":{"connection":"connected","error":null,"next_tick_in_ms":1000,"values":[)json"
        R"json({"id":"s-1f3a","status":"ok","value":142.0,"live":true,"received_at_ms":120400},)json"
        R"json({"id":"s-88c0","status":"waiting","value":null,"live":false},)json"
        R"json({"id":"s-99aa","status":"ok","value":true,"live":true},)json"
        R"json({"id":"s-bb00","status":"offline","value":null,"live":false}]}})json");

    CHECK(s.sensors.connection == telaviva::HaConnection::Connected);
    CHECK(!s.sensors.error.has_value());
    CHECK_EQ(s.sensors.nextTickInMs.value_or(0), uint64_t{1000});
    CHECK_EQ(s.sensors.values.size(), std::size_t{4});
    if (s.sensors.values.size() != 4) {
        return;
    }
    const telaviva::SensorValueSnapshot& numeric = s.sensors.values[0];
    CHECK_EQ(numeric.id, std::string("s-1f3a"));
    CHECK(numeric.status == telaviva::SensorStatus::Ok);
    CHECK(numeric.number.has_value() && *numeric.number == 142.0);
    CHECK(!numeric.flag.has_value());
    CHECK(numeric.live);
    CHECK_EQ(numeric.receivedAtMs.value_or(0), uint64_t{120400});

    const telaviva::SensorValueSnapshot& waiting = s.sensors.values[1];
    CHECK(waiting.status == telaviva::SensorStatus::Waiting);
    CHECK(!waiting.number.has_value());
    CHECK(!waiting.flag.has_value());
    CHECK(!waiting.live);
    CHECK(!waiting.receivedAtMs.has_value());

    const telaviva::SensorValueSnapshot& boolean = s.sensors.values[2];
    CHECK(boolean.status == telaviva::SensorStatus::Ok);
    CHECK(!boolean.number.has_value());
    CHECK(boolean.flag.has_value() && *boolean.flag);

    CHECK(s.sensors.values[3].status == telaviva::SensorStatus::Offline);
}

TEST(sensor_settings_snapshot_state_connection_error_and_unknown_names)
{
    const telaviva::Snapshot s = telaviva::parseSnapshot(
        R"json({"sensors":{"connection":"connecting","error":"tls_untrusted","next_tick_in_ms":null,"values":[]}})json");
    CHECK(s.sensors.connection == telaviva::HaConnection::Connecting);
    CHECK_EQ(s.sensors.error.value_or(""), std::string("tls_untrusted"));
    CHECK(!s.sensors.nextTickInMs.has_value());

    const telaviva::Snapshot disconnected = telaviva::parseSnapshot(R"json({"sensors":{"connection":"disconnected"}})json");
    CHECK(disconnected.sensors.connection == telaviva::HaConnection::Disconnected);

    // Names this build does not know read as the inert value: disabled, and waiting for a status.
    const telaviva::Snapshot unknown = telaviva::parseSnapshot(
        R"json({"sensors":{"connection":"reconnecting","values":[{"id":"s-1","status":"stale","value":null,"live":false}]}})json");
    CHECK(unknown.sensors.connection == telaviva::HaConnection::Disabled);
    CHECK_EQ(unknown.sensors.values.size(), std::size_t{1});
    if (unknown.sensors.values.size() == 1) {
        CHECK(unknown.sensors.values[0].status == telaviva::SensorStatus::Waiting);
    }
}

// Home Assistant step output

TEST(sensor_settings_step_output_parses_effects_and_deadline)
{
    const telaviva::HaStepResult r = telaviva::parseHaStepResult(
        R"json({"effects":[)json"
        R"json({"type":"open","connection":7,"url":"ws://homeassistant.local:8123/api/websocket"},)json"
        R"json({"type":"send","connection":7,"text":"{\"type\":\"auth\",\"access_token\":\"t\"}"},)json"
        R"json({"type":"close","connection":7},)json"
        R"json({"type":"submit_command","command_json":"{\"type\":\"sensor_state\",\"at_ms\":120500}"}],)json"
        R"json("next_deadline_ms":150500,"browse":null})json");

    CHECK_EQ(r.effects.size(), std::size_t{4});
    if (r.effects.size() == 4) {
        const telaviva::HaEffect& open = r.effects[0];
        CHECK(open.type == telaviva::HaEffectType::Open);
        CHECK_EQ(open.connection, uint64_t{7});
        CHECK_EQ(open.url, std::string("ws://homeassistant.local:8123/api/websocket"));

        const telaviva::HaEffect& send = r.effects[1];
        CHECK(send.type == telaviva::HaEffectType::Send);
        CHECK_EQ(send.connection, uint64_t{7});
        CHECK_EQ(send.text, std::string(R"({"type":"auth","access_token":"t"})"));

        const telaviva::HaEffect& close = r.effects[2];
        CHECK(close.type == telaviva::HaEffectType::Close);
        CHECK_EQ(close.connection, uint64_t{7});

        const telaviva::HaEffect& command = r.effects[3];
        CHECK(command.type == telaviva::HaEffectType::SubmitCommand);
        CHECK_EQ(command.commandJson, std::string(R"({"type":"sensor_state","at_ms":120500})"));
    }
    CHECK_EQ(r.nextDeadlineMs.value_or(0), uint64_t{150500});
    CHECK(!r.browse.has_value());
}

TEST(sensor_settings_step_output_browse_entities_fields)
{
    const telaviva::HaStepResult r = telaviva::parseHaStepResult(
        R"json({"effects":[],"next_deadline_ms":null,"browse":{"state":"connected","error":null,"truncated":false,"entities":[)json"
        R"json({"entity_id":"sensor.office_illuminance","name":"Office illuminance","kind":"numeric","device_class":"illuminance","unit":"lx","text":"142","relevant":true},)json"
        R"json({"entity_id":"binary_sensor.desk_occupancy","name":"Desk occupancy","kind":"boolean","text":"off","relevant":false},)json"
        R"json({"entity_id":"person.owner","name":"Owner","kind":"boolean","device_class":null,"unit":null,"text":"home","relevant":false}]}})json");

    CHECK(!r.nextDeadlineMs.has_value());
    CHECK(r.browse.has_value());
    if (!r.browse) {
        return;
    }
    const telaviva::HaBrowseSnapshot& browse = *r.browse;
    CHECK(browse.state == telaviva::HaConnection::Connected);
    CHECK(!browse.error.has_value());
    CHECK(!browse.truncated);
    CHECK_EQ(browse.entities.size(), std::size_t{3});
    if (browse.entities.size() != 3) {
        return;
    }
    const telaviva::HaBrowseEntity& illuminance = browse.entities[0];
    CHECK_EQ(illuminance.entityId, std::string("sensor.office_illuminance"));
    CHECK_EQ(illuminance.name, std::string("Office illuminance"));
    CHECK(illuminance.kind == telaviva::SensorKind::Numeric);
    CHECK(illuminance.deviceClass.has_value() && *illuminance.deviceClass == "illuminance");
    CHECK(illuminance.unit.has_value() && *illuminance.unit == "lx");
    CHECK_EQ(illuminance.text, std::string("142"));
    CHECK(illuminance.relevant);

    const telaviva::HaBrowseEntity& occupancy = browse.entities[1];
    CHECK(occupancy.kind == telaviva::SensorKind::Boolean);
    CHECK(!occupancy.unit.has_value());
    CHECK(!occupancy.relevant);

    // A null device class and unit read as absent.
    const telaviva::HaBrowseEntity& owner = browse.entities[2];
    CHECK(!owner.deviceClass.has_value());
    CHECK(!owner.unit.has_value());
    CHECK_EQ(owner.text, std::string("home"));
}

TEST(sensor_settings_step_output_reads_the_normalized_address)
{
    const telaviva::HaStepResult normalized = telaviva::parseHaStepResult(
        R"json({"effects":[],"next_deadline_ms":null,"browse":null,"url":"http://homeassistant.local:8123"})json");
    CHECK(normalized.url.has_value());
    CHECK_EQ(normalized.url.value_or(""), std::string("http://homeassistant.local:8123"));

    // The core refused the text: the address is empty.
    const telaviva::HaStepResult refused = telaviva::parseHaStepResult(R"json({"effects":[],"url":null})json");
    CHECK(!refused.url.has_value());
}

TEST(sensor_settings_step_output_browse_state_failed_reads_as_disconnected)
{
    const telaviva::HaStepResult r = telaviva::parseHaStepResult(
        R"json({"effects":[],"next_deadline_ms":null,"browse":{"state":"failed","error":"auth","truncated":false,"entities":[]}})json");
    CHECK(r.browse.has_value());
    if (r.browse) {
        CHECK(r.browse->state == telaviva::HaConnection::Disconnected);
        CHECK_EQ(r.browse->error.value_or(""), std::string("auth"));
    }
}

// One sensor with a curve of three points for monitor m1.
namespace {

telaviva::SensorSettings replaceFixture()
{
    telaviva::SensorSettings sensors;
    telaviva::SensorItem item;
    item.id = "s-lux";
    item.name = "Lux";
    item.kind = telaviva::SensorKind::Numeric;
    item.entityId = "sensor.lux";
    sensors.items.push_back(item);
    sensors.monitors["m1"].sensorId = std::string("s-lux");
    sensors.monitors["m1"].curves["s-lux"] = {telaviva::SensorCurvePoint{5.0, 10.0}, telaviva::SensorCurvePoint{100.0, 50.0},
                                              telaviva::SensorCurvePoint{800.0, 90.0}};
    return sensors;
}

}  // namespace

TEST(sensor_settings_replace_point_moves_it_and_keeps_the_curve_sorted)
{
    telaviva::SensorSettings sensors = replaceFixture();
    CHECK(telaviva::replaceSensorCurvePoint(sensors, "m1", "s-lux", 100.0, 300.0, 60.0));
    const std::vector<telaviva::SensorCurvePoint> points = telaviva::sensorCurveFor(sensors, "m1", "s-lux");
    CHECK_EQ(points.size(), std::size_t{3});
    if (points.size() != 3) {
        return;
    }
    CHECK_EQ(points[0].value, 5.0);
    CHECK_EQ(points[1].value, 300.0);
    CHECK_EQ(points[1].brightness, 60.0);
    CHECK_EQ(points[2].value, 800.0);
}

TEST(sensor_settings_replace_point_matches_the_stored_value_exactly)
{
    telaviva::SensorSettings sensors = replaceFixture();
    // The display rounds to whole numbers, but the stored value is 100.0 exactly: a near value matches nothing.
    CHECK(!telaviva::replaceSensorCurvePoint(sensors, "m1", "s-lux", 100.0000001, 300.0, 60.0));
    CHECK_EQ(telaviva::sensorCurveFor(sensors, "m1", "s-lux").size(), std::size_t{3});
    CHECK_EQ(telaviva::sensorCurveFor(sensors, "m1", "s-lux")[1].value, 100.0);
}

TEST(sensor_settings_replace_point_with_the_same_value_changes_only_brightness)
{
    telaviva::SensorSettings sensors = replaceFixture();
    CHECK(telaviva::replaceSensorCurvePoint(sensors, "m1", "s-lux", 100.0, 100.0, 70.0));
    const std::vector<telaviva::SensorCurvePoint> points = telaviva::sensorCurveFor(sensors, "m1", "s-lux");
    CHECK_EQ(points.size(), std::size_t{3});
    if (points.size() == 3) {
        CHECK_EQ(points[1].value, 100.0);
        CHECK_EQ(points[1].brightness, 70.0);
    }
}

TEST(sensor_settings_replace_point_refuses_a_value_another_point_has_and_changes_nothing)
{
    telaviva::SensorSettings sensors = replaceFixture();
    const telaviva::SensorSettings before = sensors;
    CHECK(!telaviva::canReplaceSensorCurvePoint(sensors, "m1", "s-lux", 5.0, 800.0, 20.0));
    CHECK(!telaviva::replaceSensorCurvePoint(sensors, "m1", "s-lux", 5.0, 800.0, 20.0));
    const std::vector<telaviva::SensorCurvePoint> points = telaviva::sensorCurveFor(sensors, "m1", "s-lux");
    const std::vector<telaviva::SensorCurvePoint> expected = telaviva::sensorCurveFor(before, "m1", "s-lux");
    CHECK_EQ(points.size(), expected.size());
    if (points.size() == expected.size()) {
        for (std::size_t i = 0; i < points.size(); ++i) {
            CHECK_EQ(points[i].value, expected[i].value);
            CHECK_EQ(points[i].brightness, expected[i].brightness);
        }
    }
}

TEST(sensor_settings_replace_point_refuses_bad_input)
{
    telaviva::SensorSettings sensors = replaceFixture();
    // No point at the old value, a brightness out of 1 to 100, a value that is not a number, and an unknown sensor.
    CHECK(!telaviva::replaceSensorCurvePoint(sensors, "m1", "s-lux", 7.0, 9.0, 20.0));
    CHECK(!telaviva::replaceSensorCurvePoint(sensors, "m1", "s-lux", 100.0, 300.0, 0.5));
    CHECK(!telaviva::replaceSensorCurvePoint(sensors, "m1", "s-lux", 100.0, 300.0, 101.0));
    CHECK(!telaviva::replaceSensorCurvePoint(sensors, "m1", "s-lux", 100.0, std::nan(""), 20.0));
    CHECK(!telaviva::replaceSensorCurvePoint(sensors, "m1", "s-other", 100.0, 300.0, 20.0));
    CHECK(!telaviva::replaceSensorCurvePoint(sensors, "m2", "s-lux", 100.0, 300.0, 20.0));
    CHECK_EQ(telaviva::sensorCurveFor(sensors, "m1", "s-lux")[1].value, 100.0);
}

TEST(sensor_settings_step_output_browse_error_and_truncated)
{
    const telaviva::HaStepResult r = telaviva::parseHaStepResult(
        R"json({"effects":[{"type":"close","connection":2}],"next_deadline_ms":99,"browse":{"state":"disconnected","error":"unreachable","truncated":true,"entities":[]}})json");
    CHECK_EQ(r.effects.size(), std::size_t{1});
    CHECK_EQ(r.nextDeadlineMs.value_or(0), uint64_t{99});
    CHECK(r.browse.has_value());
    if (r.browse) {
        CHECK(r.browse->state == telaviva::HaConnection::Disconnected);
        CHECK_EQ(r.browse->error.value_or(""), std::string("unreachable"));
        CHECK(r.browse->truncated);
        CHECK(r.browse->entities.empty());
    }
}

TEST(sensor_settings_step_output_missing_keys_read_as_defaults)
{
    const telaviva::HaStepResult r = telaviva::parseHaStepResult("{}");
    CHECK(r.effects.empty());
    CHECK(!r.nextDeadlineMs.has_value());
    CHECK(!r.browse.has_value());
}

TEST(sensor_settings_step_output_rejects_unknown_or_untyped_effects)
{
    bool unknownThrew = false;
    try {
        telaviva::parseHaStepResult(R"json({"effects":[{"type":"publish","topic":"x"}],"next_deadline_ms":null,"browse":null})json");
    } catch (const std::invalid_argument&) {
        unknownThrew = true;
    }
    CHECK(unknownThrew);

    bool untypedThrew = false;
    try {
        telaviva::parseHaStepResult(R"json({"effects":[{"connection":1}]})json");
    } catch (const std::invalid_argument&) {
        untypedThrew = true;
    }
    CHECK(untypedThrew);

    bool malformedThrew = false;
    try {
        telaviva::parseHaStepResult(R"({"effects":)");
    } catch (const std::invalid_argument&) {
        malformedThrew = true;
    }
    CHECK(malformedThrew);
}

// update_settings

TEST(sensor_settings_payload_replaces_the_whole_sensors_object)
{
    telaviva::SensorSettings settings = twoSensors();
    settings.brightnessEnabled = true;
    const std::string json = telaviva::buildSensorsPayload(settings);
    CHECK_EQ(json, std::string(R"json({"type":"update_settings","settings":{"sensors":)json") +
                       telaviva::buildSensorSettingsJson(settings) + "}}");
    // The general settings payload never carries the sensors object.
    CHECK(!has(telaviva::buildSettingsPayload(telaviva::SettingsDraft{}), "\"sensors\""));
}

// Editing rules: add

TEST(sensor_settings_add_sensor_uses_prefixed_lowercase_id)
{
    telaviva::SensorSettings settings;
    const std::function<uint32_t()> next = []() -> uint32_t { return 0xABCDEF01u; };
    const std::optional<std::string> id =
        telaviva::addSensor(settings, makeItem("ignored", "  Office light  ", telaviva::SensorKind::Numeric), next);
    CHECK_EQ(id.value_or(""), std::string("s-abcdef01"));
    CHECK_EQ(settings.items.size(), std::size_t{1});
    if (settings.items.size() == 1) {
        CHECK_EQ(settings.items[0].id, std::string("s-abcdef01"));
        CHECK_EQ(settings.items[0].name, std::string("Office light"));
        CHECK_EQ(settings.items[0].entityId, std::string("sensor.office_illuminance"));
    }
}

TEST(sensor_settings_add_sensor_random_id_has_expected_shape)
{
    telaviva::SensorSettings settings;
    const std::optional<std::string> id =
        telaviva::addSensor(settings, makeItem("", "Lux", telaviva::SensorKind::Numeric));
    CHECK(id.has_value());
    if (id) {
        CHECK_EQ(id->size(), std::size_t{10});
        CHECK(id->rfind("s-", 0) == 0);
        bool lowerHex = true;
        for (std::size_t i = 2; i < id->size(); ++i) {
            const char c = (*id)[i];
            lowerHex = lowerHex && ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'));
        }
        CHECK(lowerHex);
    }
}

TEST(sensor_settings_add_sensor_retries_when_the_id_is_taken)
{
    telaviva::SensorSettings settings;
    settings.items.push_back(makeItem("s-00000001", "Lux", telaviva::SensorKind::Numeric));
    std::size_t calls = 0;
    const std::function<uint32_t()> next = [&calls]() -> uint32_t { return calls++ == 0 ? 1u : 2u; };
    const std::optional<std::string> id =
        telaviva::addSensor(settings, makeItem("", "Desk", telaviva::SensorKind::Boolean), next);
    CHECK_EQ(id.value_or(""), std::string("s-00000002"));
    CHECK_EQ(calls, std::size_t{2});
    CHECK_EQ(settings.items.size(), std::size_t{2});
}

TEST(sensor_settings_add_sensor_gives_up_when_every_id_is_taken)
{
    telaviva::SensorSettings settings;
    settings.items.push_back(makeItem("s-00000001", "Lux", telaviva::SensorKind::Numeric));
    const std::function<uint32_t()> next = []() -> uint32_t { return 1u; };
    CHECK(!telaviva::addSensor(settings, makeItem("", "Desk", telaviva::SensorKind::Numeric), next).has_value());
    CHECK_EQ(settings.items.size(), std::size_t{1});
}

TEST(sensor_settings_add_sensor_refuses_a_full_list_and_an_invalid_name)
{
    telaviva::SensorSettings full;
    for (int i = 0; i < 32; ++i) {
        full.items.push_back(makeItem("s-" + std::to_string(i), "Lux", telaviva::SensorKind::Numeric));
    }
    CHECK(!telaviva::addSensor(full, makeItem("", "Desk", telaviva::SensorKind::Numeric)).has_value());
    CHECK_EQ(full.items.size(), std::size_t{32});

    telaviva::SensorSettings settings;
    CHECK(!telaviva::addSensor(settings, makeItem("", "   ", telaviva::SensorKind::Numeric)).has_value());
    CHECK(settings.items.empty());
}

// Editing rules: rename

TEST(sensor_settings_rename_trims_the_name)
{
    telaviva::SensorSettings settings = twoSensors();
    CHECK(telaviva::renameSensor(settings, "s-a", "  Desk lamp \t"));
    CHECK_EQ(settings.items[0].name, std::string("Desk lamp"));
    CHECK(!telaviva::renameSensor(settings, "s-missing", "Anything"));
}

TEST(sensor_settings_rename_rejects_empty_long_and_control_names)
{
    telaviva::SensorSettings settings = twoSensors();
    CHECK(!telaviva::renameSensor(settings, "s-a", ""));
    CHECK(!telaviva::renameSensor(settings, "s-a", "   "));
    CHECK(!telaviva::renameSensor(settings, "s-a", "a\tb"));
    CHECK(!telaviva::renameSensor(settings, "s-a", "a\nb"));
    CHECK(!telaviva::renameSensor(settings, "s-a", "a\xC2\x85" "b"));
    CHECK(!telaviva::renameSensor(settings, "s-a", std::string(65, 'x')));
    CHECK_EQ(settings.items[0].name, std::string("Lux"));

    CHECK(telaviva::renameSensor(settings, "s-a", std::string(64, 'x')));
    CHECK_EQ(settings.items[0].name.size(), std::size_t{64});
}

// The limit counts characters, not bytes: 64 two-byte characters are 128 bytes and still valid.
TEST(sensor_settings_rename_counts_characters_not_bytes)
{
    telaviva::SensorSettings settings = twoSensors();
    std::string sixtyFour;
    for (int i = 0; i < 64; ++i) {
        sixtyFour += "\xC3\xA9";
    }
    CHECK(telaviva::renameSensor(settings, "s-a", sixtyFour));
    CHECK_EQ(settings.items[0].name, sixtyFour);

    std::string sixtyFive = sixtyFour + "\xC3\xA9";
    CHECK(!telaviva::renameSensor(settings, "s-a", sixtyFive));
    CHECK_EQ(settings.items[0].name, sixtyFour);
}

// Editing rules: remove

TEST(sensor_settings_remove_sensor_clears_every_reference)
{
    telaviva::SensorSettings settings = twoSensors();
    settings.presenceSource = telaviva::PresenceSource::CameraAndSensor;
    settings.presenceSensorId = "s-a";

    telaviva::MonitorSensorSettings m1;
    m1.sensorId = "s-a";
    m1.curves["s-a"] = {point(5, 12)};
    m1.curves["s-b"] = {point(1, 1)};
    telaviva::MonitorSensorSettings m2;
    m2.sensorId = "s-b";
    m2.curves["s-a"] = {point(5, 12)};
    telaviva::MonitorSensorSettings m3;
    m3.sensorId = "s-a";
    telaviva::MonitorSensorSettings m4;
    m4.curves["s-a"] = {point(5, 12)};
    telaviva::MonitorSensorSettings m5;
    settings.monitors = {{"m1", m1}, {"m2", m2}, {"m3", m3}, {"m4", m4}, {"m5", m5}};

    telaviva::removeSensor(settings, "s-a");

    CHECK_EQ(settings.items.size(), std::size_t{1});
    if (settings.items.size() == 1) {
        CHECK_EQ(settings.items[0].id, std::string("s-b"));
    }
    // m1 keeps its other curve, m2 keeps its sensor, and m3, m4 and m5 hold nothing any more.
    CHECK_EQ(settings.monitors.size(), std::size_t{2});
    const auto kept1 = settings.monitors.find("m1");
    CHECK(kept1 != settings.monitors.end());
    if (kept1 != settings.monitors.end()) {
        CHECK(!kept1->second.sensorId.has_value());
        CHECK_EQ(kept1->second.curves.size(), std::size_t{1});
        CHECK(kept1->second.curves.count("s-b") == 1);
    }
    const auto kept2 = settings.monitors.find("m2");
    CHECK(kept2 != settings.monitors.end());
    if (kept2 != settings.monitors.end()) {
        CHECK_EQ(kept2->second.sensorId.value_or(""), std::string("s-b"));
        CHECK(kept2->second.curves.empty());
    }
    CHECK(settings.monitors.count("m3") == 0);
    CHECK(settings.monitors.count("m4") == 0);
    CHECK(settings.monitors.count("m5") == 0);

    CHECK(!settings.presenceSensorId.has_value());
    CHECK(settings.presenceSource == telaviva::PresenceSource::CameraAndSensor);
}

TEST(sensor_settings_remove_sensor_keeps_other_presence_sensor_and_source)
{
    telaviva::SensorSettings settings = twoSensors();
    settings.presenceSource = telaviva::PresenceSource::Sensor;
    settings.presenceSensorId = "s-b";
    telaviva::removeSensor(settings, "s-a");
    CHECK_EQ(settings.presenceSensorId.value_or(""), std::string("s-b"));
    CHECK(settings.presenceSource == telaviva::PresenceSource::Sensor);

    telaviva::removeSensor(settings, "s-b");
    CHECK(!settings.presenceSensorId.has_value());
    CHECK(settings.presenceSource == telaviva::PresenceSource::Sensor);
}

// Editing rules: usage

TEST(sensor_settings_usage_lists_monitors_whatever_the_brightness_source)
{
    telaviva::SensorSettings settings = twoSensors();
    telaviva::MonitorSensorSettings monitorA;
    monitorA.sensorId = "s-a";
    telaviva::MonitorSensorSettings monitorB;
    monitorB.sensorId = "s-a";
    settings.monitors = {{"win-b", monitorB}, {"win-a", monitorA}};
    settings.presenceSensorId = "s-a";
    settings.presenceSource = telaviva::PresenceSource::Camera;

    // Brightness from sensors is off, but the monitors still name the sensor, so its removal must still be confirmed.
    settings.brightnessEnabled = false;
    const telaviva::SensorUsage off = telaviva::sensorUsage(settings, "s-a");
    CHECK_EQ(off.monitorIds.size(), std::size_t{2});
    if (off.monitorIds.size() == 2) {
        CHECK_EQ(off.monitorIds[0], std::string("win-a"));
        CHECK_EQ(off.monitorIds[1], std::string("win-b"));
    }
    CHECK(!off.presence);

    settings.brightnessEnabled = true;
    const telaviva::SensorUsage on = telaviva::sensorUsage(settings, "s-a");
    CHECK_EQ(on.monitorIds.size(), std::size_t{2});
    if (on.monitorIds.size() == 2) {
        CHECK_EQ(on.monitorIds[0], std::string("win-a"));
        CHECK_EQ(on.monitorIds[1], std::string("win-b"));
    }
    // The camera is the presence source, so the sensor is not used for presence.
    CHECK(!on.presence);

    // s-b is not the monitor's sensor and not the presence sensor, so nothing uses it.
    const telaviva::SensorUsage none = telaviva::sensorUsage(settings, "s-b");
    CHECK(none.monitorIds.empty());
    CHECK(!none.presence);
}

TEST(sensor_settings_usage_presence_follows_the_presence_source)
{
    telaviva::SensorSettings settings = twoSensors();
    settings.presenceSensorId = "s-b";

    settings.presenceSource = telaviva::PresenceSource::Sensor;
    CHECK(telaviva::sensorUsage(settings, "s-b").presence);
    CHECK(!telaviva::sensorUsage(settings, "s-a").presence);

    settings.presenceSource = telaviva::PresenceSource::CameraAndSensor;
    CHECK(telaviva::sensorUsage(settings, "s-b").presence);

    settings.presenceSource = telaviva::PresenceSource::Camera;
    CHECK(!telaviva::sensorUsage(settings, "s-b").presence);
}

TEST(sensor_settings_usage_counts_a_monitor_with_points_for_the_sensor)
{
    telaviva::SensorSettings settings = twoSensors();
    telaviva::MonitorSensorSettings monitor;
    monitor.curves["s-b"] = { telaviva::SensorCurvePoint{ 10.0, 40.0 } };
    settings.monitors = {{"win-c", monitor}};

    // The points stay in the settings whatever the source, so the monitor is listed for s-b and not for s-a.
    settings.brightnessEnabled = false;
    const telaviva::SensorUsage usage = telaviva::sensorUsage(settings, "s-b");
    CHECK_EQ(usage.monitorIds.size(), std::size_t{1});
    if (usage.monitorIds.size() == 1) {
        CHECK_EQ(usage.monitorIds[0], std::string("win-c"));
    }
    CHECK(telaviva::sensorUsage(settings, "s-a").monitorIds.empty());
}

// Access token erasure: the stored token of a previous address goes when the address changes or is cleared

TEST(sensor_settings_token_erasure_follows_the_address)
{
    telaviva::SensorServerSettings before;
    before.enabled = true;
    before.url = "http://homeassistant.local:8123";

    // Unchanged address: the enabled switch erases nothing.
    telaviva::SensorServerSettings sameAddress = before;
    sameAddress.enabled = false;
    CHECK(!telaviva::tokenToErase(before, before).has_value());
    CHECK(!telaviva::tokenToErase(before, sameAddress).has_value());

    // Address change: the token filed under the old address goes.
    telaviva::SensorServerSettings moved = before;
    moved.url = "https://homeassistant.example";
    CHECK_EQ(telaviva::tokenToErase(before, moved).value_or(""), std::string("http://homeassistant.local:8123"));

    // Server removed: the address is cleared, which counts as a change of address.
    telaviva::SensorServerSettings removed = before;
    removed.enabled = false;
    removed.url.clear();
    CHECK_EQ(telaviva::tokenToErase(before, removed).value_or(""), std::string("http://homeassistant.local:8123"));

    // Nothing is filed under an empty address, so setting a first address erases nothing.
    const telaviva::SensorServerSettings empty{};
    CHECK(!telaviva::tokenToErase(empty, before).has_value());
}

// Entity IDs and sensor kinds

TEST(sensor_settings_entity_id_rules)
{
    CHECK(telaviva::isValidEntityId("sensor.office_illuminance"));
    CHECK(telaviva::isValidEntityId("binary_sensor.desk_2"));
    CHECK(!telaviva::isValidEntityId(""));
    CHECK(!telaviva::isValidEntityId("sensor"));
    CHECK(!telaviva::isValidEntityId("sensor."));
    CHECK(!telaviva::isValidEntityId(".office"));
    CHECK(!telaviva::isValidEntityId("sensor.a.b"));
    CHECK(!telaviva::isValidEntityId("Sensor.office"));
    CHECK(!telaviva::isValidEntityId("sensor.office-light"));
    CHECK(!telaviva::isValidEntityId("sensor.office light"));
    // 255 bytes is the most an entity ID may hold.
    CHECK(telaviva::isValidEntityId("sensor." + std::string(248, 'a')));
    CHECK(!telaviva::isValidEntityId("sensor." + std::string(249, 'a')));
}

TEST(sensor_settings_sensor_kind_follows_the_domain)
{
    CHECK(telaviva::sensorKindForEntity("sensor.office_illuminance") == telaviva::SensorKind::Numeric);
    CHECK(telaviva::sensorKindForEntity("number.volume") == telaviva::SensorKind::Numeric);
    CHECK(telaviva::sensorKindForEntity("input_number.target") == telaviva::SensorKind::Numeric);
    CHECK(telaviva::sensorKindForEntity("binary_sensor.desk_occupancy") == telaviva::SensorKind::Boolean);
    CHECK(telaviva::sensorKindForEntity("input_boolean.away") == telaviva::SensorKind::Boolean);
    CHECK(telaviva::sensorKindForEntity("person.owner") == telaviva::SensorKind::Boolean);
    CHECK(telaviva::sensorKindForEntity("device_tracker.phone") == telaviva::SensorKind::Boolean);
    // Other domains and invalid IDs have no sensor kind.
    CHECK(!telaviva::sensorKindForEntity("light.kitchen").has_value());
    CHECK(!telaviva::sensorKindForEntity("sensor").has_value());
    CHECK(!telaviva::sensorKindForEntity("Sensor.office").has_value());
}

TEST(sensor_settings_curve_brightness_is_a_whole_percent)
{
    // The slider and the typed field give whole numbers; a fraction, NaN and infinity are refused.
    CHECK(telaviva::wholePercent(1.0));
    CHECK(telaviva::wholePercent(42.0));
    CHECK(telaviva::wholePercent(100.0));
    CHECK(!telaviva::wholePercent(42.5));
    CHECK(!telaviva::wholePercent(std::numeric_limits<double>::quiet_NaN()));
    CHECK(!telaviva::wholePercent(std::numeric_limits<double>::infinity()));
    CHECK(!telaviva::wholePercent(-std::numeric_limits<double>::infinity()));
}

// Server address: the core's normalization is the contract; the sensor name rules are checked above.
TEST(sensor_settings_server_url_defaults_to_empty)
{
    const telaviva::SensorServerSettings server;
    CHECK(!server.enabled);
    CHECK_EQ(server.url, std::string());
}
