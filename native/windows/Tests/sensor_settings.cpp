// Tests for the MQTT sensor models: the settings.sensors object, the sensor state and browse list
// in the snapshot, the MQTT step output, the editing rules and the server field checks.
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
#include <map>
#include <optional>
#include <sstream>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace {

// The contract's settings.sensors example (specs/archived/mqtt-sensor-sources/contracts.md), with a
// real monitor id in place of the placeholder. The encoder writes keys in this order, so the
// example is also the exact expected encoding.
const char* const kContractSensors =
    R"json({"server":{"enabled":true,"host":"192.168.1.10","port":1883,"username":"telaviva","tls":false},)json"
    R"json("items":[{"id":"s-1f3a","name":"Office light","kind":"numeric","topic":"zigbee2mqtt/office","field":"/illuminance","availability_topic":"zigbee2mqtt/office/availability"},)json"
    R"json({"id":"s-88c0","name":"Desk radar","kind":"boolean","topic":"zigbee2mqtt/desk","field":"/occupancy","availability_topic":"","present":"true","absent":"false"}],)json"
    R"json("brightness_enabled":true,"monitors":{"win-GSM-23456-873459-1f3a9c2b":{"sensor_id":"s-1f3a","curves":{"s-1f3a":[{"value":5,"brightness":12},{"value":800,"brightness":85}]}}},)json"
    R"json("presence_source":"camera","presence_sensor_id":null,"absence_wait_s":5})json";

// The encoding of a default settings.sensors object, as the core writes it.
const char* const kDefaultSensors =
    R"json({"server":{"enabled":false,"host":"","port":1883,"username":"","tls":false},"items":[],"brightness_enabled":false,"monitors":{},"presence_source":"camera","presence_sensor_id":null,"absence_wait_s":5})json";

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
    item.topic = "zigbee2mqtt/" + id;
    if (kind == telaviva::SensorKind::Boolean) {
        item.present = std::string("true");
        item.absent = std::string("false");
    }
    return item;
}

telaviva::SensorCurvePoint point(double value, double brightness)
{
    return telaviva::SensorCurvePoint{value, brightness};
}

// A snapshot that holds the numeric sensor s-a and the boolean sensor s-b, both listed in
// settings.sensors, with the monitor win-a reading from s-a.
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
    CHECK_EQ(sensors.server.host, std::string("192.168.1.10"));
    CHECK_EQ(sensors.server.port, uint16_t{1883});
    CHECK_EQ(sensors.server.username, std::string("telaviva"));
    CHECK(!sensors.server.tls);
    CHECK_EQ(sensors.items.size(), std::size_t{2});
    if (sensors.items.size() == 2) {
        CHECK(sensors.items[0].kind == telaviva::SensorKind::Numeric);
        CHECK(!sensors.items[0].present.has_value());
        CHECK_EQ(sensors.items[0].field, std::string("/illuminance"));
        CHECK(sensors.items[1].kind == telaviva::SensorKind::Boolean);
        CHECK_EQ(sensors.items[1].present.value_or(""), std::string("true"));
        CHECK_EQ(sensors.items[1].absent.value_or(""), std::string("false"));
        CHECK_EQ(sensors.items[1].availabilityTopic, std::string(""));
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

// A numeric item never carries present or absent, even when the model holds them; a boolean item does.
TEST(sensor_settings_present_and_absent_only_for_boolean_items)
{
    telaviva::SensorSettings settings;
    telaviva::SensorItem numeric = makeItem("s-a", "Lux", telaviva::SensorKind::Numeric);
    numeric.present = std::string("true");
    numeric.absent = std::string("false");
    settings.items.push_back(numeric);
    const std::string numericJson = telaviva::buildSensorSettingsJson(settings);
    CHECK(!has(numericJson, "present"));
    CHECK(!has(numericJson, "absent"));

    settings.items[0] = makeItem("s-b", "Desk", telaviva::SensorKind::Boolean);
    const std::string booleanJson = telaviva::buildSensorSettingsJson(settings);
    CHECK(has(booleanJson, R"("present":"true","absent":"false"})"));
}

// Null sensor references stay null, both the monitor's and the presence sensor's.
TEST(sensor_settings_null_sensor_ids_stay_null)
{
    telaviva::SensorSettings settings;
    settings.monitors["win-a"] = telaviva::MonitorSensorSettings{};
    CHECK_EQ(telaviva::buildSensorSettingsJson(settings),
             std::string(R"json({"server":{"enabled":false,"host":"","port":1883,"username":"","tls":false},"items":[],"brightness_enabled":false,"monitors":{"win-a":{"sensor_id":null,"curves":{}}},"presence_source":"camera","presence_sensor_id":null,"absence_wait_s":5})json"));
}

TEST(sensor_settings_old_snapshot_without_sensors_decodes_to_defaults)
{
    // A snapshot from a core before the feature has no sensors keys at all.
    const telaviva::Snapshot s = telaviva::parseSnapshot(
        R"json({"revision":3,"settings":{"locale":"auto","presence_protection_enabled":true},"camera":{"status":"ready"}})json");
    CHECK_EQ(s.revision, uint64_t{3});
    CHECK(s.settings.presence_protection_enabled);
    CHECK_EQ(telaviva::buildSensorSettingsJson(s.settings.sensors), std::string(kDefaultSensors));
    CHECK(s.sensors.connection == telaviva::MqttConnection::Disabled);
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
    CHECK(s.sensors.connection == telaviva::MqttConnection::Disabled);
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
    CHECK_EQ(s.server.port, uint16_t{1883});
    CHECK(s.items.empty());
    CHECK(s.monitors.empty());
}

TEST(sensor_settings_fixtures_carry_default_sensors)
{
    for (const char* name : {"snapshot-basic.json", "snapshot-with-action.json"}) {
        const telaviva::Snapshot s = parseFixture(name);
        CHECK_EQ(telaviva::buildSensorSettingsJson(s.settings.sensors), std::string(kDefaultSensors));
        CHECK(s.sensors.connection == telaviva::MqttConnection::Disabled);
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

    CHECK(s.sensors.connection == telaviva::MqttConnection::Connected);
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
    CHECK(s.sensors.connection == telaviva::MqttConnection::Connecting);
    CHECK_EQ(s.sensors.error.value_or(""), std::string("tls_untrusted"));
    CHECK(!s.sensors.nextTickInMs.has_value());

    const telaviva::Snapshot disconnected = telaviva::parseSnapshot(R"json({"sensors":{"connection":"disconnected"}})json");
    CHECK(disconnected.sensors.connection == telaviva::MqttConnection::Disconnected);

    // Names this build does not know read as the inert value: disabled, and waiting for a status.
    const telaviva::Snapshot unknown = telaviva::parseSnapshot(
        R"json({"sensors":{"connection":"reconnecting","values":[{"id":"s-1","status":"stale","value":null,"live":false}]}})json");
    CHECK(unknown.sensors.connection == telaviva::MqttConnection::Disabled);
    CHECK_EQ(unknown.sensors.values.size(), std::size_t{1});
    if (unknown.sensors.values.size() == 1) {
        CHECK(unknown.sensors.values[0].status == telaviva::SensorStatus::Waiting);
    }
}

// MQTT step output

TEST(sensor_settings_step_output_parses_effects_and_deadline)
{
    const telaviva::MqttStepResult r = telaviva::parseMqttStepResult(
        R"json({"effects":[)json"
        R"json({"type":"open","connection":7,"host":"192.168.1.10","port":1883,"tls":false},)json"
        R"json({"type":"send","connection":7,"hex":"c000"},)json"
        R"json({"type":"close","connection":7},)json"
        R"json({"type":"submit_command","command_json":"{\"type\":\"sensor_state\",\"at_ms\":120500}"}],)json"
        R"json("next_deadline_ms":150500,"browse":null})json");

    CHECK_EQ(r.effects.size(), std::size_t{4});
    if (r.effects.size() == 4) {
        const telaviva::MqttEffect& open = r.effects[0];
        CHECK(open.type == telaviva::MqttEffectType::Open);
        CHECK_EQ(open.connection, uint64_t{7});
        CHECK_EQ(open.host, std::string("192.168.1.10"));
        CHECK_EQ(open.port, uint16_t{1883});
        CHECK(!open.tls);

        const telaviva::MqttEffect& send = r.effects[1];
        CHECK(send.type == telaviva::MqttEffectType::Send);
        CHECK_EQ(send.connection, uint64_t{7});
        CHECK_EQ(send.hex, std::string("c000"));

        const telaviva::MqttEffect& close = r.effects[2];
        CHECK(close.type == telaviva::MqttEffectType::Close);
        CHECK_EQ(close.connection, uint64_t{7});

        const telaviva::MqttEffect& command = r.effects[3];
        CHECK(command.type == telaviva::MqttEffectType::SubmitCommand);
        CHECK_EQ(command.commandJson, std::string(R"({"type":"sensor_state","at_ms":120500})"));
    }
    CHECK_EQ(r.nextDeadlineMs.value_or(0), uint64_t{150500});
    CHECK(!r.browse.has_value());
}

TEST(sensor_settings_step_output_browse_list_fields)
{
    const telaviva::MqttStepResult r = telaviva::parseMqttStepResult(
        R"json({"effects":[],"next_deadline_ms":null,"browse":{"state":"connected","error":null,"truncated":false,"topics":[)json"
        R"json({"topic":"zigbee2mqtt/office","retained":true,"fields":[)json"
        R"json({"field":"/illuminance","text":"142","kinds":["numeric"]},)json"
        R"json({"field":"/occupancy","text":"true","kinds":["boolean"],"pair":["true","false"]},)json"
        R"json({"field":"","text":"1","kinds":["numeric","boolean"],"pair":["1","0"]},)json"
        R"json({"field":"/state","text":"online","kinds":[]}],)json"
        R"json("availability_topic":"zigbee2mqtt/office/availability"}]}})json");

    CHECK(!r.nextDeadlineMs.has_value());
    CHECK(r.browse.has_value());
    if (!r.browse) {
        return;
    }
    const telaviva::MqttBrowseSnapshot& browse = *r.browse;
    CHECK(browse.state == telaviva::MqttConnection::Connected);
    CHECK(!browse.error.has_value());
    CHECK(!browse.truncated);
    CHECK_EQ(browse.topics.size(), std::size_t{1});
    if (browse.topics.size() != 1) {
        return;
    }
    const telaviva::MqttBrowseTopic& topic = browse.topics[0];
    CHECK_EQ(topic.topic, std::string("zigbee2mqtt/office"));
    CHECK(topic.retained);
    CHECK_EQ(topic.availabilityTopic, std::string("zigbee2mqtt/office/availability"));
    CHECK_EQ(topic.fields.size(), std::size_t{4});
    if (topic.fields.size() != 4) {
        return;
    }
    CHECK_EQ(topic.fields[0].field, std::string("/illuminance"));
    CHECK_EQ(topic.fields[0].text, std::string("142"));
    CHECK_EQ(topic.fields[0].kinds.size(), std::size_t{1});
    CHECK(!topic.fields[0].pair.has_value());

    CHECK_EQ(topic.fields[1].kinds.size(), std::size_t{1});
    CHECK(topic.fields[1].kinds.size() == 1 && topic.fields[1].kinds[0] == telaviva::SensorKind::Boolean);
    CHECK(topic.fields[1].pair.has_value());
    if (topic.fields[1].pair) {
        CHECK_EQ(topic.fields[1].pair->first, std::string("true"));
        CHECK_EQ(topic.fields[1].pair->second, std::string("false"));
    }

    CHECK_EQ(topic.fields[2].kinds.size(), std::size_t{2});
    CHECK(topic.fields[2].kinds.size() == 2 && topic.fields[2].kinds[0] == telaviva::SensorKind::Numeric &&
          topic.fields[2].kinds[1] == telaviva::SensorKind::Boolean);
    CHECK(topic.fields[2].pair.has_value());

    CHECK(topic.fields[3].kinds.empty());
}

TEST(sensor_settings_browse_topic_decodes_received_at_ms_when_present)
{
    const telaviva::MqttStepResult r = telaviva::parseMqttStepResult(
        R"json({"effects":[],"next_deadline_ms":null,"browse":{"state":"connected","error":null,"truncated":false,"topics":[)json"
        R"json({"topic":"t/x","retained":false,"fields":[],"availability_topic":"","received_at_ms":250},)json"
        R"json({"topic":"t/y","retained":false,"fields":[],"availability_topic":""}]}})json");
    CHECK(r.browse.has_value());
    if (!r.browse || r.browse->topics.size() != 2) {
        CHECK(false);
        return;
    }
    CHECK(r.browse->topics[0].receivedAtMs.has_value());
    CHECK_EQ(r.browse->topics[0].receivedAtMs.value_or(0), uint64_t{250});
    CHECK(!r.browse->topics[1].receivedAtMs.has_value());
}

namespace {

// One numeric sensor with a curve of three points for monitor m1.
telaviva::SensorSettings replaceFixture()
{
    telaviva::SensorSettings sensors;
    telaviva::SensorItem item;
    item.id = "s-lux";
    item.name = "Lux";
    item.kind = telaviva::SensorKind::Numeric;
    item.topic = "t/lux";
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
    const telaviva::MqttStepResult r = telaviva::parseMqttStepResult(
        R"json({"effects":[{"type":"close","connection":2}],"next_deadline_ms":99,"browse":{"state":"disconnected","error":"unreachable","truncated":true,"topics":[]}})json");
    CHECK_EQ(r.effects.size(), std::size_t{1});
    CHECK_EQ(r.nextDeadlineMs.value_or(0), uint64_t{99});
    CHECK(r.browse.has_value());
    if (r.browse) {
        CHECK(r.browse->state == telaviva::MqttConnection::Disconnected);
        CHECK_EQ(r.browse->error.value_or(""), std::string("unreachable"));
        CHECK(r.browse->truncated);
        CHECK(r.browse->topics.empty());
    }
}

TEST(sensor_settings_step_output_missing_keys_read_as_defaults)
{
    const telaviva::MqttStepResult r = telaviva::parseMqttStepResult("{}");
    CHECK(r.effects.empty());
    CHECK(!r.nextDeadlineMs.has_value());
    CHECK(!r.browse.has_value());
}

TEST(sensor_settings_step_output_rejects_unknown_or_untyped_effects)
{
    bool unknownThrew = false;
    try {
        telaviva::parseMqttStepResult(R"json({"effects":[{"type":"publish","topic":"x"}],"next_deadline_ms":null,"browse":null})json");
    } catch (const std::invalid_argument&) {
        unknownThrew = true;
    }
    CHECK(unknownThrew);

    bool untypedThrew = false;
    try {
        telaviva::parseMqttStepResult(R"json({"effects":[{"connection":1}]})json");
    } catch (const std::invalid_argument&) {
        untypedThrew = true;
    }
    CHECK(untypedThrew);

    bool malformedThrew = false;
    try {
        telaviva::parseMqttStepResult(R"({"effects":)");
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

// Password keys

TEST(sensor_settings_password_keys_follow_the_address_and_port)
{
    telaviva::SensorServerSettings before;
    before.enabled = true;
    before.host = "192.168.1.10";
    before.port = 1883;
    before.username = "telaviva";

    // Unchanged: a user name, the TLS switch and the enabled switch erase nothing.
    telaviva::SensorServerSettings sameAddress = before;
    sameAddress.username = "someone-else";
    sameAddress.tls = true;
    sameAddress.enabled = false;
    CHECK(telaviva::passwordKeysToErase(before, before).empty());
    CHECK(telaviva::passwordKeysToErase(before, sameAddress).empty());

    // Address change: the password filed under the old address goes.
    telaviva::SensorServerSettings moved = before;
    moved.host = "192.168.1.11";
    const std::vector<telaviva::SensorPasswordKey> addressKeys = telaviva::passwordKeysToErase(before, moved);
    CHECK_EQ(addressKeys.size(), std::size_t{1});
    if (addressKeys.size() == 1) {
        CHECK_EQ(addressKeys[0].host, std::string("192.168.1.10"));
        CHECK_EQ(addressKeys[0].port, uint16_t{1883});
    }

    // Port change: the password filed under the old port goes.
    telaviva::SensorServerSettings repicked = before;
    repicked.port = 8883;
    const std::vector<telaviva::SensorPasswordKey> portKeys = telaviva::passwordKeysToErase(before, repicked);
    CHECK_EQ(portKeys.size(), std::size_t{1});
    if (portKeys.size() == 1) {
        CHECK_EQ(portKeys[0].host, std::string("192.168.1.10"));
        CHECK_EQ(portKeys[0].port, uint16_t{1883});
    }

    // Server removed: the address is cleared, which counts as a change of address.
    telaviva::SensorServerSettings removed = before;
    removed.enabled = false;
    removed.host.clear();
    removed.username.clear();
    const std::vector<telaviva::SensorPasswordKey> removedKeys = telaviva::passwordKeysToErase(before, removed);
    CHECK_EQ(removedKeys.size(), std::size_t{1});
    if (removedKeys.size() == 1) {
        CHECK_EQ(removedKeys[0].host, std::string("192.168.1.10"));
        CHECK_EQ(removedKeys[0].port, uint16_t{1883});
    }

    // Nothing is filed under an empty address, so setting a first address erases nothing.
    const telaviva::SensorServerSettings empty{};
    CHECK(telaviva::passwordKeysToErase(empty, before).empty());
}

// Server fields

TEST(sensor_settings_host_rules)
{
    CHECK(telaviva::isValidMqttHost(""));
    CHECK(telaviva::isValidMqttHost("192.168.1.10"));
    CHECK(telaviva::isValidMqttHost(std::string(253, 'a')));
    CHECK(!telaviva::isValidMqttHost(std::string(254, 'a')));
    CHECK(!telaviva::isValidMqttHost("mqtt://broker"));
    CHECK(!telaviva::isValidMqttHost("user@broker"));
    CHECK(!telaviva::isValidMqttHost("broker name"));
    CHECK(!telaviva::isValidMqttHost("broker\tname"));
    CHECK(!telaviva::isValidMqttHost("broker\n"));
}

TEST(sensor_settings_port_rules)
{
    CHECK(!telaviva::isValidMqttPort(0));
    CHECK(telaviva::isValidMqttPort(1));
    CHECK(telaviva::isValidMqttPort(1883));
    CHECK(telaviva::isValidMqttPort(65535));
    CHECK(!telaviva::isValidMqttPort(65536));
    CHECK(!telaviva::isValidMqttPort(-1));
}

TEST(sensor_settings_username_rules)
{
    CHECK(telaviva::isValidMqttUsername(""));
    CHECK(telaviva::isValidMqttUsername(std::string(128, 'u')));
    CHECK(!telaviva::isValidMqttUsername(std::string(129, 'u')));
    CHECK(!telaviva::isValidMqttUsername(std::string("a\0b", 3)));
}

TEST(sensor_settings_topic_field_and_boolean_pair_rules)
{
    CHECK(telaviva::isValidSensorTopic("zigbee2mqtt/office"));
    CHECK(!telaviva::isValidSensorTopic(""));
    CHECK(!telaviva::isValidSensorTopic("zigbee2mqtt/#"));
    CHECK(!telaviva::isValidSensorTopic("zigbee2mqtt/+/state"));
    CHECK(!telaviva::isValidSensorTopic(std::string("a\0b", 3)));
    CHECK(telaviva::isValidSensorTopic(std::string(256, 'a')));
    CHECK(!telaviva::isValidSensorTopic(std::string(257, 'a')));

    CHECK(telaviva::isValidSensorField(""));
    CHECK(telaviva::isValidSensorField("/illuminance"));
    CHECK(!telaviva::isValidSensorField("illuminance"));
    CHECK(!telaviva::isValidSensorField(std::string("/a\0b", 4)));
    CHECK(!telaviva::isValidSensorField(std::string(257, '/')));

    CHECK(telaviva::isValidBooleanPair("true", "false"));
    CHECK(telaviva::isValidBooleanPair("ON", "off"));
    // The two values must differ ignoring case.
    CHECK(!telaviva::isValidBooleanPair("True", "true"));
    CHECK(!telaviva::isValidBooleanPair("", "false"));
    CHECK(!telaviva::isValidBooleanPair("true", ""));
    CHECK(!telaviva::isValidBooleanPair(std::string(65, 'x'), "y"));
    CHECK(telaviva::isValidBooleanPair(std::string(64, 'x'), "y"));
}
