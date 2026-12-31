#include "SensorPointSession.h"

#include "JsonCodec.h"

#include <utility>

namespace telaviva {

SensorPointSession::SensorPointSession(std::shared_ptr<ISensorPointMonitor> monitor, std::string monitorId)
    : monitor_(std::move(monitor)), monitorId_(std::move(monitorId))
{
}

void SensorPointSession::begin()
{
    if (phase_ != Phase::Idle || !monitor_) {
        return;
    }
    // The level is remembered first, so end() can put it back; the calibration then holds the monitor for the session.
    remembered_ = monitor_->brightnessPercent(monitorId_);
    monitor_->submit(buildSensorCalibration(monitorId_, true));
    phase_ = Phase::Active;
}

void SensorPointSession::setLevel(double percent)
{
    if (phase_ == Phase::Active && monitor_) {
        monitor_->setBrightness(monitorId_, percent);
    }
}

void SensorPointSession::keepLevel()
{
    kept_ = true;
}

void SensorPointSession::end()
{
    if (phase_ != Phase::Active) {
        return;
    }
    phase_ = Phase::Ended;
    if (!monitor_) {
        return;
    }
    if (!kept_ && remembered_) {
        monitor_->setBrightness(monitorId_, *remembered_);
    }
    monitor_->submit(buildSensorCalibration(monitorId_, false));
}

}  // namespace telaviva
