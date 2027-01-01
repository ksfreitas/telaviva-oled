#pragma once
// The reading line under a monitor's light sensor on the Automatic brightness page: the number when the sensor reports
// an ok number, otherwise the status the Sensors page shows for it. The rule is pure, so it is testable without WinRT;
// the page formats the number and the status text. No windows.h here.
#include "SensorSettings.h"

#include <string>
#include <vector>

namespace telaviva {

// What the reading line shows.
struct SensorReadingView {
    // True when the line shows the number; false when it shows status.
    bool showsNumber = false;
    double number = 0.0;
    // The status shown when showsNumber is false: offline, invalid or waiting. An ok sensor without a number is waiting.
    SensorStatus status = SensorStatus::Waiting;
};

// The line for one numeric sensor. value is nullptr when the snapshot holds no entry for the sensor, which counts as waiting.
SensorReadingView sensorReadingView(const SensorValueSnapshot* value);

// The entry of one sensor among a snapshot's values, or nullptr when there is none.
const SensorValueSnapshot* findSensorValue(const std::vector<SensorValueSnapshot>& values, const std::string& id);

}  // namespace telaviva
