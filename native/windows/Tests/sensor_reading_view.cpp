#include "TestHarness.h"

#include "Platform/SensorReadingView.h"

#include <optional>
#include <string>
#include <vector>

namespace {

telaviva::SensorValueSnapshot valueWith(telaviva::SensorStatus status, std::optional<double> number)
{
    telaviva::SensorValueSnapshot value;
    value.id = "sensor.office_lux";
    value.status = status;
    value.number = number;
    return value;
}

}  // namespace

TEST(sensor_reading_view_shows_an_ok_number)
{
    const telaviva::SensorValueSnapshot value = valueWith(telaviva::SensorStatus::Ok, 52.5);
    const telaviva::SensorReadingView view = telaviva::sensorReadingView(&value);
    CHECK(view.showsNumber);
    CHECK(view.number == 52.5);
}

TEST(sensor_reading_view_ok_without_a_number_shows_waiting)
{
    const telaviva::SensorValueSnapshot value = valueWith(telaviva::SensorStatus::Ok, std::nullopt);
    const telaviva::SensorReadingView view = telaviva::sensorReadingView(&value);
    CHECK(!view.showsNumber);
    CHECK(view.status == telaviva::SensorStatus::Waiting);
}

TEST(sensor_reading_view_waiting_hides_a_stale_number)
{
    const telaviva::SensorValueSnapshot value = valueWith(telaviva::SensorStatus::Waiting, 10.0);
    const telaviva::SensorReadingView view = telaviva::sensorReadingView(&value);
    CHECK(!view.showsNumber);
    CHECK(view.status == telaviva::SensorStatus::Waiting);
}

TEST(sensor_reading_view_offline_shows_offline)
{
    const telaviva::SensorValueSnapshot value = valueWith(telaviva::SensorStatus::Offline, 10.0);
    const telaviva::SensorReadingView view = telaviva::sensorReadingView(&value);
    CHECK(!view.showsNumber);
    CHECK(view.status == telaviva::SensorStatus::Offline);
}

TEST(sensor_reading_view_invalid_shows_invalid)
{
    const telaviva::SensorValueSnapshot value = valueWith(telaviva::SensorStatus::Invalid, std::nullopt);
    const telaviva::SensorReadingView view = telaviva::sensorReadingView(&value);
    CHECK(!view.showsNumber);
    CHECK(view.status == telaviva::SensorStatus::Invalid);
}

TEST(sensor_reading_view_missing_sensor_counts_as_waiting)
{
    const telaviva::SensorReadingView view = telaviva::sensorReadingView(nullptr);
    CHECK(!view.showsNumber);
    CHECK(view.status == telaviva::SensorStatus::Waiting);
}

TEST(sensor_reading_view_finds_the_entry_of_the_sensor)
{
    std::vector<telaviva::SensorValueSnapshot> values;
    values.push_back(valueWith(telaviva::SensorStatus::Ok, 1.0));
    values.back().id = "sensor.hall_lux";
    values.push_back(valueWith(telaviva::SensorStatus::Ok, 2.0));

    const telaviva::SensorValueSnapshot* found = telaviva::findSensorValue(values, "sensor.office_lux");
    CHECK(found != nullptr);
    CHECK(found != nullptr && found->number == std::optional<double>(2.0));
    CHECK(telaviva::findSensorValue(values, "sensor.kitchen_lux") == nullptr);
    CHECK(telaviva::findSensorValue({}, "sensor.office_lux") == nullptr);
}
