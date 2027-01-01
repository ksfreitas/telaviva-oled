// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "SensorPointDialog.xaml.h"
#include "Host/SensorPageSupport.h"
#include "Host/SettingsPageSupport.h"
#include "Host/Strings.h"
#include "Platform/JsonCodec.h"
#include "Platform/SensorPointSession.h"
#include "Platform/SensorSettings.h"
#include "Platform/SettingsModel.h"

#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>

#include <algorithm>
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
// Sensor values show up to six decimals, so a stored value prefilled for editing comes back unchanged on Save.
constexpr double kValueIncrement = 0.000001;
// The brightness of a typed point is a whole percent, as the slider gives it. A fraction is refused, not rounded.
constexpr double kBrightnessIncrement = 1.0;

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

// True for a whole number, the only brightness a point can have (as on macOS, where "42.5" keeps Save disabled).
bool wholePercent(double value)
{
    return std::isfinite(value) && std::floor(value) == value;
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
                                  bool currentLight, std::optional<telaviva::SensorCurvePoint> editing)
    {
        host_ = host;
        monitorId_ = monitorId;
        sensorId_ = sensorId;
        currentLight_ = currentLight;
        editing_ = editing;
        if (!host_) {
            return;
        }
        const char* titleKey = "sensorPoint.typeTitle";
        if (currentLight_) {
            titleKey = "sensorPoint.currentTitle";
        } else if (editing_) {
            titleKey = "sensorPoint.editTitle";
        }
        Title(winrt::box_value(loc(titleKey)));
        HelpText().Text(loc(currentLight_ ? "sensorPoint.currentHelp" : "sensorPoint.typeHelp"));
        PrimaryButtonText(loc("sensorPoint.save"));
        CloseButtonText(loc("sensors.cancel"));
        IsPrimaryButtonEnabled(false);

        // Save stores the point from the sensor's current value (current light) or the typed values, then ends the session.
        // A typed edit replaces the stored point it was opened on; a typed point is added.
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
            if (!wholePercent(brightness)) {
                args.Cancel(true);
                return;
            }
            const bool stored = editing_
                ? telaviva::replaceSensorCurvePoint(sensors, monitorId_, sensorId_, editing_->value, value, brightness)
                : telaviva::addSensorCurvePoint(sensors, monitorId_, sensorId_, value, brightness);
            if (!stored) {
                // The point is refused (a limit, a value that is not a number, or a value another point already has): the dialog stays open.
                args.Cancel(true);
                return;
            }
            host_->submit(telaviva::buildSensorsPayload(sensors));
            // Save keeps the brightness the monitor has now, and then gives the sensor back to following.
            if (session_) {
                session_->keepLevel();
                session_->end();
            }
            stopTimer();
        });

        // Cancel, Escape and a system close all land here. A Save has already ended the session by now.
        Closed([this](auto const&, auto const&) {
            if (session_) {
                session_->end();
            }
            stopTimer();
        });

        xaml::Automation::AutomationProperties::SetName(BrightnessSlider(), loc("sensorPoint.brightness"));
        BrightnessLabel().Text(loc("sensorPoint.brightness"));
        BrightnessSlider().Minimum(telaviva::kMinCurveBrightness);
        BrightnessSlider().Maximum(telaviva::kMaxCurveBrightness);
        BrightnessSlider().ValueChanged([this](auto const& sender, auto const&) {
            const double value = roundedBrightness(sender.as<xc::Slider>().Value());
            BrightnessText().Text(winrt::hstring{ percentText(value) });
            if (suppress_ || !session_) {
                return;
            }
            // Moves the monitor only while the session is active; the session ignores the call otherwise.
            session_->setLevel(value);
        });

        // The number boxes use the app language, so the separators follow the language the app shows.
        const int localeIndex = telaviva::host::indexOfLocale(host_->currentSettings().locale);
        if (const auto formatter = telaviva::host::numberFormatterFor(localeIndex, true, kValueIncrement)) {
            ValueBox().NumberFormatter(formatter);
        }
        if (const auto formatter = telaviva::host::numberFormatterFor(localeIndex, false, kBrightnessIncrement)) {
            TypedBrightnessBox().NumberFormatter(formatter);
        }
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
        // The stored point is prefilled after the formatters are set, so the boxes show it in the app language.
        if (editing_) {
            ValueBox().Value(editing_->value);
            TypedBrightnessBox().Value(editing_->brightness);
        }

        LightPanel().Visibility(currentLight_ ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
        TypedPanel().Visibility(currentLight_ ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);

        if (currentLight_) {
            // The session remembers the monitor's brightness, so Cancel can put it back, and it holds the monitor for the session.
            // The slider starts at that brightness.
            session_ = host_->beginSensorPoint(monitorId_);
            const std::optional<double> remembered = session_ ? session_->remembered() : std::nullopt;
            const double start = roundedBrightness(remembered ? *remembered : kFallbackBrightness);
            suppress_ = true;
            BrightnessSlider().Value(start);
            BrightnessText().Text(winrt::hstring{ percentText(start) });
            suppress_ = false;
        }

        refresh();
        timer_ = DispatcherQueue().CreateTimer();
        timer_.Interval(winrt::Windows::Foundation::TimeSpan{ kRefreshTicks });
        timer_.Tick([this](auto const&, auto const&) { refresh(); });
        timer_.Start();
    }

    void SensorPointDialog::EndSession()
    {
        if (session_) {
            session_->end();
        }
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
                    L"{0}", telaviva::host::formatSensorNumber(*current, snapshot.settings.locale)) });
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
            // A brightness with a fraction keeps Save disabled, as on macOS.
            const bool brightnessKnown = wholePercent(typedBrightness);
            if (editing_) {
                canSave = valueKnown && brightnessKnown &&
                          telaviva::canReplaceSensorCurvePoint(sensors, monitorId_, sensorId_, editing_->value, typedValue, typedBrightness);
            } else {
                canSave = valueKnown && brightnessKnown &&
                          telaviva::canAddSensorCurvePoint(sensors, monitorId_, sensorId_, typedValue, typedBrightness);
            }
        }
        IsPrimaryButtonEnabled(canSave);

        // A full curve refuses a new value, and the dialog says so. Replacing a stored point never adds one, so it is never full.
        const bool full = !editing_ && valueKnown && !canSave && pointCount(sensors, monitorId_, sensorId_) >= telaviva::kMaxCurvePoints;
        FullText().Text(loc("sensorPoint.full"));
        FullText().Visibility(full ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
    }

    void SensorPointDialog::stopTimer()
    {
        if (timer_) {
            timer_.Stop();
        }
    }
}
