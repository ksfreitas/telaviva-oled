// Tests for the automatic brightness sensor mapping: the curve editing rules per monitor and sensor, the
// brightness and presence source rules, the sensor status keys, and the command shapes the Automatic brightness
// and Protection pages send.
#include "TestHarness.h"
#include "Platform/JsonCodec.h"
#include "Platform/SensorSettings.h"
#include "Platform/SensorStatusText.h"
#include "Platform/SettingsModel.h"

#include <cstddef>
#include <limits>
#include <optional>
#include <string>

namespace {

using telaviva::BrightnessSource;
using telaviva::PresenceSource;
using telaviva::SensorItem;
using telaviva::SensorKind;
using telaviva::SensorSettings;

bool contains(const std::string& text, const std::string& fragment)
{
    return text.find(fragment) != std::string::npos;
}

SensorItem numericItem(const std::string& id)
{
    SensorItem item;
    item.id = id;
    item.name = "Light " + id;
    item.kind = SensorKind::Numeric;
    item.topic = "zigbee2mqtt/" + id;
    item.field = "/illuminance";
    return item;
}

SensorItem booleanItem(const std::string& id)
{
    SensorItem item;
    item.id = id;
    item.name = "Presence " + id;
    item.kind = SensorKind::Boolean;
    item.topic = "zigbee2mqtt/" + id;
    item.field = "/occupancy";
    item.present = "true";
    item.absent = "false";
    return item;
}

// Two numeric sensors, "s-1" and "s-2", and one boolean sensor, "b-1".
SensorSettings sampleSettings()
{
    SensorSettings settings;
    settings.items = { numericItem("s-1"), numericItem("s-2"), booleanItem("b-1") };
    return settings;
}

std::size_t curveSize(const SensorSettings& settings, const std::string& monitor, const std::string& sensor)
{
    return telaviva::sensorCurveFor(settings, monitor, sensor).size();
}

}  // namespace

TEST(sensor_mapping_adds_points_sorted_and_replaces_the_same_value)
{
    SensorSettings settings = sampleSettings();
    CHECK(telaviva::addSensorCurvePoint(settings, "m1", "s-1", 800.0, 85.0));
    CHECK(telaviva::addSensorCurvePoint(settings, "m1", "s-1", 5.0, 12.0));
    CHECK(telaviva::addSensorCurvePoint(settings, "m1", "s-1", 300.0, 40.0));

    const auto curve = telaviva::sensorCurveFor(settings, "m1", "s-1");
    CHECK_EQ(curve.size(), std::size_t{3});
    CHECK(curve.size() == 3 && curve[0].value == 5.0 && curve[1].value == 300.0 && curve[2].value == 800.0);

    // A point with a value already on the curve takes the new brightness instead of adding a second point.
    CHECK(telaviva::addSensorCurvePoint(settings, "m1", "s-1", 300.0, 60.0));
    const auto replaced = telaviva::sensorCurveFor(settings, "m1", "s-1");
    CHECK_EQ(replaced.size(), std::size_t{3});
    CHECK(replaced.size() == 3 && replaced[1].brightness == 60.0);
}

TEST(sensor_mapping_refuses_points_outside_the_rules)
{
    SensorSettings settings = sampleSettings();
    CHECK(!telaviva::addSensorCurvePoint(settings, "m1", "s-1", 5.0, 0.0));
    CHECK(!telaviva::addSensorCurvePoint(settings, "m1", "s-1", 5.0, 101.0));
    CHECK(!telaviva::addSensorCurvePoint(settings, "m1", "s-1", std::numeric_limits<double>::quiet_NaN(), 50.0));
    // A boolean sensor and an unknown sensor have no curve.
    CHECK(!telaviva::addSensorCurvePoint(settings, "m1", "b-1", 1.0, 50.0));
    CHECK(!telaviva::addSensorCurvePoint(settings, "m1", "missing", 1.0, 50.0));
    // A refused point changes nothing.
    CHECK(settings.monitors.empty());
    // The limits of the brightness range are accepted.
    CHECK(telaviva::addSensorCurvePoint(settings, "m1", "s-1", 5.0, 1.0));
    CHECK(telaviva::addSensorCurvePoint(settings, "m1", "s-1", 6.0, 100.0));
}

TEST(sensor_mapping_limits_points_per_curve_to_32)
{
    SensorSettings settings = sampleSettings();
    for (int value = 1; value <= 32; ++value) {
        CHECK(telaviva::addSensorCurvePoint(settings, "m1", "s-1", value, 50.0));
    }
    CHECK_EQ(curveSize(settings, "m1", "s-1"), telaviva::kMaxCurvePoints);
    CHECK(!telaviva::canAddSensorCurvePoint(settings, "m1", "s-1", 33.0, 50.0));
    CHECK(!telaviva::addSensorCurvePoint(settings, "m1", "s-1", 33.0, 50.0));
    CHECK_EQ(curveSize(settings, "m1", "s-1"), telaviva::kMaxCurvePoints);
}

TEST(sensor_mapping_limits_curves_per_monitor_to_16)
{
    SensorSettings settings;
    for (int i = 1; i <= 17; ++i) {
        settings.items.push_back(numericItem("s-" + std::to_string(i)));
    }
    for (int i = 1; i <= 16; ++i) {
        CHECK(telaviva::addSensorCurvePoint(settings, "m1", "s-" + std::to_string(i), 10.0, 50.0));
    }
    CHECK(!telaviva::addSensorCurvePoint(settings, "m1", "s-17", 10.0, 50.0));
    // Another monitor has its own allowance of curves.
    CHECK(telaviva::addSensorCurvePoint(settings, "m2", "s-17", 10.0, 50.0));
}

TEST(sensor_mapping_removes_one_point_and_keeps_the_sensor_choice)
{
    SensorSettings settings = sampleSettings();
    telaviva::setMonitorSensor(settings, "m1", std::optional<std::string>("s-1"));
    CHECK(telaviva::addSensorCurvePoint(settings, "m1", "s-1", 5.0, 12.0));
    CHECK(telaviva::addSensorCurvePoint(settings, "m1", "s-1", 800.0, 85.0));

    CHECK(telaviva::removeSensorCurvePoint(settings, "m1", "s-1", 5.0));
    CHECK_EQ(curveSize(settings, "m1", "s-1"), std::size_t{1});
    CHECK(!telaviva::removeSensorCurvePoint(settings, "m1", "s-1", 5.0));

    // Removing the last point keeps the monitor entry, because the monitor still has its sensor.
    CHECK(telaviva::removeSensorCurvePoint(settings, "m1", "s-1", 800.0));
    CHECK(settings.monitors.count("m1") == 1);
    CHECK(settings.monitors["m1"].sensorId == std::optional<std::string>("s-1"));
}

TEST(sensor_mapping_switching_the_sensor_keeps_each_sensors_curve)
{
    SensorSettings settings = sampleSettings();
    telaviva::setMonitorSensor(settings, "m1", std::optional<std::string>("s-1"));
    CHECK(telaviva::addSensorCurvePoint(settings, "m1", "s-1", 5.0, 12.0));

    telaviva::setMonitorSensor(settings, "m1", std::optional<std::string>("s-2"));
    CHECK_EQ(curveSize(settings, "m1", "s-1"), std::size_t{1});
    CHECK_EQ(curveSize(settings, "m1", "s-2"), std::size_t{0});
    CHECK(settings.monitors["m1"].sensorId == std::optional<std::string>("s-2"));
}

TEST(sensor_mapping_chooses_only_numeric_sensors_for_a_monitor)
{
    SensorSettings settings = sampleSettings();
    // A boolean or unknown sensor id changes nothing.
    telaviva::setMonitorSensor(settings, "m1", std::optional<std::string>("b-1"));
    CHECK(settings.monitors.find("m1") == settings.monitors.end());
    telaviva::setMonitorSensor(settings, "m1", std::optional<std::string>("missing"));
    CHECK(settings.monitors.find("m1") == settings.monitors.end());

    telaviva::setMonitorSensor(settings, "m1", std::optional<std::string>("s-1"));
    CHECK(settings.monitors.find("m1") != settings.monitors.end());
    // Choosing none drops the entry when it has no curves.
    telaviva::setMonitorSensor(settings, "m1", std::nullopt);
    CHECK(settings.monitors.find("m1") == settings.monitors.end());
}

TEST(sensor_mapping_lists_sensors_of_one_kind_in_order)
{
    const SensorSettings settings = sampleSettings();
    const auto numeric = telaviva::sensorsOfKind(settings, SensorKind::Numeric);
    CHECK_EQ(numeric.size(), std::size_t{2});
    CHECK(numeric.size() == 2 && numeric[0].id == "s-1" && numeric[1].id == "s-2");
    const auto booleans = telaviva::sensorsOfKind(settings, SensorKind::Boolean);
    CHECK_EQ(booleans.size(), std::size_t{1});
}

TEST(sensor_mapping_source_maps_to_the_two_switches)
{
    CHECK(telaviva::brightnessSourceFor(false, false) == BrightnessSource::Off);
    CHECK(telaviva::brightnessSourceFor(true, false) == BrightnessSource::LaptopScreen);
    CHECK(telaviva::brightnessSourceFor(false, true) == BrightnessSource::Sensor);
    // The sensor switch wins when both are on.
    CHECK(telaviva::brightnessSourceFor(true, true) == BrightnessSource::Sensor);

    const telaviva::BrightnessSwitches off = telaviva::brightnessSwitchesFor(BrightnessSource::Off, true);
    CHECK(!off.ambientFollowEnabled && !off.sensorBrightnessEnabled);

    const telaviva::BrightnessSwitches laptop = telaviva::brightnessSwitchesFor(BrightnessSource::LaptopScreen, false);
    CHECK(laptop.ambientFollowEnabled && !laptop.sensorBrightnessEnabled);

    // Choosing the sensor keeps the Laptop following switch as it was, so switching back needs no new calibration.
    const telaviva::BrightnessSwitches sensorKeepsLaptop = telaviva::brightnessSwitchesFor(BrightnessSource::Sensor, true);
    CHECK(sensorKeepsLaptop.ambientFollowEnabled && sensorKeepsLaptop.sensorBrightnessEnabled);
    const telaviva::BrightnessSwitches sensorOnly = telaviva::brightnessSwitchesFor(BrightnessSource::Sensor, false);
    CHECK(!sensorOnly.ambientFollowEnabled && sensorOnly.sensorBrightnessEnabled);
}

TEST(sensor_mapping_offers_the_laptop_screen_only_when_usable_or_current)
{
    CHECK(telaviva::laptopScreenOffered(true, BrightnessSource::Off));
    CHECK(!telaviva::laptopScreenOffered(false, BrightnessSource::Off));
    CHECK(!telaviva::laptopScreenOffered(false, BrightnessSource::Sensor));
    // Kept while it is the current choice, so the page still shows the choice it was given.
    CHECK(telaviva::laptopScreenOffered(false, BrightnessSource::LaptopScreen));
}

TEST(sensor_mapping_presence_source_uses_the_camera_and_sensor_as_named)
{
    CHECK(telaviva::presenceUsesCamera(PresenceSource::Camera));
    CHECK(!telaviva::presenceUsesCamera(PresenceSource::Sensor));
    CHECK(telaviva::presenceUsesCamera(PresenceSource::CameraAndSensor));
    CHECK(!telaviva::presenceUsesSensor(PresenceSource::Camera));
    CHECK(telaviva::presenceUsesSensor(PresenceSource::Sensor));
    CHECK(telaviva::presenceUsesSensor(PresenceSource::CameraAndSensor));
}

TEST(sensor_mapping_presence_sensor_is_the_only_boolean_sensor_when_there_is_one)
{
    SensorSettings one;
    one.items = { numericItem("s-1"), booleanItem("b-1") };
    telaviva::choosePresenceSource(one, PresenceSource::Sensor);
    CHECK(one.presenceSource == PresenceSource::Sensor);
    CHECK(one.presenceSensorId == std::optional<std::string>("b-1"));

    // A choice that is gone is replaced when there is exactly one boolean sensor.
    SensorSettings stale = one;
    stale.presenceSensorId = std::string("gone");
    telaviva::choosePresenceSource(stale, PresenceSource::CameraAndSensor);
    CHECK(stale.presenceSensorId == std::optional<std::string>("b-1"));

    // With several boolean sensors the user chooses, so none is picked.
    SensorSettings several = sampleSettings();
    several.items.push_back(booleanItem("b-2"));
    telaviva::choosePresenceSource(several, PresenceSource::Sensor);
    CHECK(!several.presenceSensorId.has_value());

    // The camera source does not use the sensor, so the choice is kept as it is.
    SensorSettings camera = one;
    telaviva::choosePresenceSource(camera, PresenceSource::Camera);
    CHECK(camera.presenceSource == PresenceSource::Camera);
    CHECK(camera.presenceSensorId == std::optional<std::string>("b-1"));
}

TEST(sensor_mapping_status_keys_follow_the_core_states)
{
    CHECK(telaviva::sensorBrightnessStatusKey("following", "sensor") == "ambient.sensorStatus.following");
    CHECK(telaviva::sensorBrightnessStatusKey("calibrating", "none") == "ambient.sensorStatus.calibrating");
    CHECK(telaviva::sensorBrightnessStatusKey("not_configured", "none") == "ambient.sensorStatus.notConfigured");
    CHECK(telaviva::sensorBrightnessStatusKey("held", "sensor") == "flyout.sensorHeld");
    CHECK(telaviva::sensorBrightnessStatusKey("waiting", "sensor") == "flyout.sensorWaiting");
    CHECK(telaviva::sensorBrightnessStatusKey("fallback", "laptop") == "flyout.sensorFallbackLaptop");
    CHECK(telaviva::sensorBrightnessStatusKey("fallback", "none") == "flyout.sensorFallbackManual");
    CHECK(telaviva::sensorBrightnessStatusKey("off", "none").empty());
}

TEST(sensor_mapping_brightness_source_payload_writes_both_switches_and_the_sensors)
{
    SensorSettings sensors = sampleSettings();
    sensors.brightnessEnabled = true;
    const std::string payload = telaviva::buildBrightnessSourcePayload(true, sensors);
    CHECK(contains(payload, "\"type\":\"update_settings\""));
    CHECK(contains(payload, "\"settings\":{\"ambient_follow_enabled\":true,\"sensors\":{"));
    CHECK(contains(payload, "\"brightness_enabled\":true"));
}

TEST(sensor_mapping_sensor_calibration_command_names_the_monitor_and_state)
{
    const std::string on = telaviva::buildSensorCalibration("win-1", true);
    CHECK(contains(on, "\"type\":\"sensor_calibration\""));
    CHECK(contains(on, "\"monitor_id\":\"win-1\""));
    CHECK(contains(on, "\"active\":true"));
    const std::string off = telaviva::buildSensorCalibration("win-1", false);
    CHECK(contains(off, "\"active\":false"));
}
