// Tests for the sensor point session: the trial brightness of the "use the current light" mode, as the dialog and the
// app's shutdown end it. The monitor is a recording fake, so each test checks the exact sequence of calls.
#include "TestHarness.h"

#include "Platform/JsonCodec.h"
#include "Platform/SensorPointSession.h"

#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace {

// Records every call in order. A percent is written with the default stream format, so 70 reads as "70".
class RecordingMonitor : public telaviva::ISensorPointMonitor {
public:
    explicit RecordingMonitor(std::optional<double> brightness) : brightness_(brightness) {}

    std::optional<double> brightnessPercent(const std::string& monitorId) override
    {
        calls.push_back("read " + monitorId);
        return brightness_;
    }

    void setBrightness(const std::string& monitorId, double percent) override
    {
        std::ostringstream text;
        text << "set " << monitorId << ' ' << percent;
        calls.push_back(text.str());
    }

    void submit(const std::string& json) override { calls.push_back("submit " + json); }

    std::vector<std::string> calls;

private:
    std::optional<double> brightness_;
};

const std::string kOn = telaviva::buildSensorCalibration("win-1", true);
const std::string kOff = telaviva::buildSensorCalibration("win-1", false);

}  // namespace

TEST(sensor_point_session_cancel_restores_the_remembered_level_then_ends_calibration)
{
    auto monitor = std::make_shared<RecordingMonitor>(std::optional<double>(40.0));
    telaviva::SensorPointSession session(monitor, "win-1");
    session.begin();
    session.setLevel(70.0);
    session.end();

    const std::vector<std::string> expected = {"read win-1", "submit " + kOn, "set win-1 70", "set win-1 40", "submit " + kOff};
    CHECK(monitor->calls == expected);
    CHECK(!session.active());
    CHECK(session.remembered() == std::optional<double>(40.0));
}

TEST(sensor_point_session_save_keeps_the_level_and_ends_calibration_without_a_restore)
{
    auto monitor = std::make_shared<RecordingMonitor>(std::optional<double>(40.0));
    telaviva::SensorPointSession session(monitor, "win-1");
    session.begin();
    session.setLevel(70.0);
    session.keepLevel();
    session.end();

    const std::vector<std::string> expected = {"read win-1", "submit " + kOn, "set win-1 70", "submit " + kOff};
    CHECK(monitor->calls == expected);
}

TEST(sensor_point_session_second_end_does_nothing)
{
    auto monitor = std::make_shared<RecordingMonitor>(std::optional<double>(40.0));
    telaviva::SensorPointSession session(monitor, "win-1");
    session.begin();
    session.setLevel(70.0);
    session.end();
    const std::size_t afterFirst = monitor->calls.size();
    session.end();
    session.setLevel(90.0);
    CHECK_EQ(monitor->calls.size(), afterFirst);
}

TEST(sensor_point_session_end_before_begin_and_a_second_begin_do_nothing_extra)
{
    auto monitor = std::make_shared<RecordingMonitor>(std::optional<double>(40.0));
    telaviva::SensorPointSession session(monitor, "win-1");
    session.setLevel(70.0);
    session.end();
    CHECK(monitor->calls.empty());

    session.begin();
    session.begin();
    CHECK_EQ(monitor->calls.size(), std::size_t{2});
    CHECK(session.active());
}

TEST(sensor_point_session_unreadable_level_ends_calibration_without_a_restore)
{
    auto monitor = std::make_shared<RecordingMonitor>(std::nullopt);
    telaviva::SensorPointSession session(monitor, "win-1");
    session.begin();
    session.setLevel(70.0);
    session.end();

    const std::vector<std::string> expected = {"read win-1", "submit " + kOn, "set win-1 70", "submit " + kOff};
    CHECK(monitor->calls == expected);
    CHECK(!session.remembered().has_value());
}

TEST(sensor_point_session_shutdown_end_restores_and_the_dialog_end_after_it_does_nothing)
{
    // The controller and the dialog hold the same session. Shutdown ends it first, while the monitor writes still run.
    auto monitor = std::make_shared<RecordingMonitor>(std::optional<double>(40.0));
    std::shared_ptr<telaviva::SensorPointSession> controller = std::make_shared<telaviva::SensorPointSession>(monitor, "win-1");
    std::shared_ptr<telaviva::SensorPointSession> dialog = controller;
    controller->begin();
    dialog->setLevel(70.0);

    controller->end();
    dialog->keepLevel();
    dialog->end();

    const std::vector<std::string> expected = {"read win-1", "submit " + kOn, "set win-1 70", "set win-1 40", "submit " + kOff};
    CHECK(monitor->calls == expected);
}

TEST(sensor_point_session_without_a_monitor_is_inert)
{
    telaviva::SensorPointSession session(nullptr, "win-1");
    session.begin();
    session.setLevel(70.0);
    session.end();
    CHECK(!session.active());
    CHECK(!session.remembered().has_value());
}
