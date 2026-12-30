// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "SensorPointDialog.xaml.h"
#include "Host/SensorPageSupport.h"
#include "Host/SettingsPageSupport.h"
#include "Host/Strings.h"
#include "Platform/JsonCodec.h"
#include "Platform/SensorSettings.h"
#include "Platform/SettingsModel.h"

#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <string>

#if __has_include("SensorPointDialog.g.cpp")
#include "SensorPointDialog.g.cpp"
#endif

namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;
namespace xc = winrt::Microsoft::UI::Xaml::Controls;

// 500 ms in 100 ns ticks. The sensor value is read this often while the dialog is open.
constexpr std::int64_t kRefreshTicks = 5'000'000;
// The brightness the slider starts at when the monitor's brightness cannot be read.
constexpr double kFallbackBrightness = 50.0;

using telaviva::host::loc;

// The monitor brightness as a whole percent, the value the slider and its text show.
double roundedBrightness(double value)
{
    return std::clamp(std::round(value), telaviva::kMinCurveBrightness, telaviva::kMaxCurveBrightness);
}

std::wstring percentText(double value)
{
    return std::to_wstring(static_cast<int>(roundedBrightness(value))) + L"%";
}

// The sensor's current value, when it has an ok numeric reading. Empty for waiting, offline, invalid or boolean readings.
std::optional<double> currentValueOf(const telaviva::Snapshot& snapshot, const std::string& sensorId)
{
    for (const telaviva::SensorValueSnapshot& value : snapshot.sensors.values) {
        if (value.id == sensorId) {
            if (value.status == telaviva::SensorStatus::Ok && value.number && std::isfinite(*value.number)) {
                return value.number;
            }
            return std::nullopt;
        }
    }
    return std::nullopt;
}

std::size_t pointCount(const telaviva::SensorSettings& sensors, const std::string& monitorId, const std::string& sensorId)
{
    return telaviva::sensorCurveFor(sensors, monitorId, sensorId).size();
}

}  // namespace

namespace winrt::TelaViva::implementation
{
    SensorPointDialog::SensorPointDialog()
    {
        InitializeComponent();
    }

    void SensorPointDialog::Start(telaviva::host::ISettingsHost* host, const std::string& monitorId, const std::string& sensorId,
                                  bool currentLight)
    {
        host_ = host;
        monitorId_ = monitorId;
        sensorId_ = sensorId;
        currentLight_ = currentLight;
        if (!host_) {
            return;
        }
        Title(winrt::box_value(loc(currentLight_ ? "sensorPoint.currentTitle" : "sensorPoint.typeTitle")));
        HelpText().Text(loc(currentLight_ ? "sensorPoint.currentHelp" : "sensorPoint.typeHelp"));
        PrimaryButtonText(loc("sensorPoint.save"));
        CloseButtonText(loc("sensors.cancel"));
        IsPrimaryButtonEnabled(false);

        // Save stores the point from the sensor's current value (current light) or the typed values, then ends the session.
        PrimaryButtonClick([this](xc::ContentDialog const&, xc::ContentDialogButtonClickEventArgs const& args) {
            if (!host_) {
                args.Cancel(true);
                return;
            }
            const telaviva::Snapshot snapshot = host_->latestSnapshot();
            telaviva::SensorSettings sensors = snapshot.settings.sensors;
            double value = 0.0;
            if (currentLight_) {
                const std::optional<double> current = currentValueOf(snapshot, sensorId_);
                if (!current) {
                    args.Cancel(true);
                    return;
                }
                value = *current;
            } else {
                value = ValueBox().Value();
            }
            const double brightness = currentLight_ ? roundedBrightness(BrightnessSlider().Value()) : TypedBrightnessBox().Value();
            if (!telaviva::addSensorCurvePoint(sensors, monitorId_, sensorId_, value, brightness)) {
                // The point is refused (a limit, or a value that is not a number): the dialog stays open.
                args.Cancel(true);
                return;
            }
            host_->submit(telaviva::buildSensorsPayload(sensors));
            // Save keeps the brightness the monitor has now, and then gives the sensor back to following.
            endCalibration(false);
            stopTimer();
        });

        // Cancel, Escape and a system close all land here. A Save has already ended the session by now.
        Closed([this](auto const&, auto const&) {
            endCalibration(true);
            stopTimer();
        });

        xaml::Automation::AutomationProperties::SetName(BrightnessSlider(), loc("sensorPoint.brightness"));
        BrightnessLabel().Text(loc("sensorPoint.brightness"));
        BrightnessSlider().Minimum(telaviva::kMinCurveBrightness);
        BrightnessSlider().Maximum(telaviva::kMaxCurveBrightness);
        BrightnessSlider().ValueChanged([this](auto const& sender, auto const&) {
            const double value = roundedBrightness(sender.as<xc::Slider>().Value());
            BrightnessText().Text(winrt::hstring{ percentText(value) });
            if (suppress_ || !host_ || !calibrating_) {
                return;
            }
            host_->setMonitorBrightness(monitorId_, value);
        });

        ValueBox().Header(winrt::box_value(loc("sensorPoint.value")));
        ValueBox().Minimum(std::numeric_limits<double>::lowest());
        ValueBox().Maximum(std::numeric_limits<double>::max());
        ValueBox().ValueChanged([this](xc::NumberBox const&, xc::NumberBoxValueChangedEventArgs const&) { refresh(); });
        TypedBrightnessBox().Header(winrt::box_value(loc("sensorPoint.brightness")));
        TypedBrightnessBox().Minimum(telaviva::kMinCurveBrightness);
        TypedBrightnessBox().Maximum(telaviva::kMaxCurveBrightness);
        TypedBrightnessBox().SmallChange(1.0);
        TypedBrightnessBox().LargeChange(10.0);
        TypedBrightnessBox().Value(kFallbackBrightness);
        TypedBrightnessBox().ValueChanged([this](xc::NumberBox const&, xc::NumberBoxValueChangedEventArgs const&) { refresh(); });

        LightPanel().Visibility(currentLight_ ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
        TypedPanel().Visibility(currentLight_ ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);

        if (currentLight_) {
            // The monitor's brightness is remembered first, so Cancel can put it back. The slider starts there.
            remembered_ = host_->monitorBrightnessPercent(monitorId_);
            const double start = roundedBrightness(remembered_ ? *remembered_ : kFallbackBrightness);
            suppress_ = true;
            BrightnessSlider().Value(start);
            BrightnessText().Text(winrt::hstring{ percentText(start) });
            suppress_ = false;
            // The sensor holds this monitor until the session ends, so the sensor value does not move it meanwhile.
            host_->submit(telaviva::buildSensorCalibration(monitorId_, true));
            calibrating_ = true;
        }

        refresh();
        timer_ = DispatcherQueue().CreateTimer();
        timer_.Interval(winrt::Windows::Foundation::TimeSpan{ kRefreshTicks });
        timer_.Tick([this](auto const&, auto const&) { refresh(); });
        timer_.Start();
    }

    void SensorPointDialog::EndSession()
    {
        endCalibration(true);
        stopTimer();
    }

    void SensorPointDialog::refresh()
    {
        if (!host_) {
            return;
        }
        const telaviva::Snapshot snapshot = host_->latestSnapshot();
        const telaviva::SensorSettings& sensors = snapshot.settings.sensors;
        const std::optional<double> current = currentValueOf(snapshot, sensorId_);

        bool canSave = false;
        bool valueKnown = false;
        if (currentLight_) {
            if (current) {
                SensorValueText().Text(winrt::hstring{ telaviva::host::fillPlaceholder(telaviva::host::Str("sensorPoint.valueNow"),
                    L"{0}", telaviva::host::formatSensorNumber(*current)) });
                NoValueText().Text(winrt::hstring{});
                NoValueText().Visibility(xaml::Visibility::Collapsed);
            } else {
                SensorValueText().Text(winrt::hstring{});
                NoValueText().Text(loc("sensorPoint.noValue"));
                NoValueText().Visibility(xaml::Visibility::Visible);
            }
            valueKnown = current.has_value();
            canSave = current && telaviva::canAddSensorCurvePoint(sensors, monitorId_, sensorId_, *current,
                                                                  roundedBrightness(BrightnessSlider().Value()));
        } else {
            const double typedValue = ValueBox().Value();
            const double typedBrightness = TypedBrightnessBox().Value();
            valueKnown = std::isfinite(typedValue);
            canSave = valueKnown && !std::isnan(typedBrightness) &&
                      telaviva::canAddSensorCurvePoint(sensors, monitorId_, sensorId_, typedValue, typedBrightness);
        }
        IsPrimaryButtonEnabled(canSave);

        // A full curve refuses a new value, and the dialog says so. A value already on the curve is still replaced.
        const bool full = valueKnown && !canSave && pointCount(sensors, monitorId_, sensorId_) >= telaviva::kMaxCurvePoints;
        FullText().Text(loc("sensorPoint.full"));
        FullText().Visibility(full ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
    }

    void SensorPointDialog::endCalibration(bool restoreBrightness)
    {
        if (!calibrating_ || !host_) {
            return;
        }
        calibrating_ = false;
        if (restoreBrightness && remembered_) {
            host_->setMonitorBrightness(monitorId_, *remembered_);
        }
        host_->submit(telaviva::buildSensorCalibration(monitorId_, false));
    }

    void SensorPointDialog::stopTimer()
    {
        if (timer_) {
            timer_.Stop();
        }
    }
}
