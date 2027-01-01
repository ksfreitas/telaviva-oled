#include "SensorReadingView.h"

namespace telaviva {

SensorReadingView sensorReadingView(const SensorValueSnapshot* value)
{
    SensorReadingView view;
    if (value == nullptr) {
        return view;
    }
    if (value->status == SensorStatus::Ok) {
        // An ok sensor without a number has no reading yet, which the Sensors page shows as waiting.
        if (value->number) {
            view.showsNumber = true;
            view.number = *value->number;
        }
        return view;
    }
    // Offline and invalid keep their own text; a number the sensor reports with another status is not shown.
    view.status = value->status;
    return view;
}

const SensorValueSnapshot* findSensorValue(const std::vector<SensorValueSnapshot>& values, const std::string& id)
{
    for (const SensorValueSnapshot& value : values) {
        if (value.id == id) {
            return &value;
        }
    }
    return nullptr;
}

}  // namespace telaviva
