// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "AutomaticBrightnessPage.xaml.h"
#include "CalibrationDialog.xaml.h"
#include "SensorPointDialog.xaml.h"
#include "Host/SensorPageSupport.h"
#include "Host/SettingRow.h"
#include "Host/SettingsPageSupport.h"
#include "Host/Strings.h"
#include "Platform/SensorReadingView.h"
#include "Platform/SensorSettings.h"
#include "Platform/SensorStatusText.h"
#include "Platform/SettingsModel.h"

#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if __has_include("AutomaticBrightnessPage.g.cpp")
#include "AutomaticBrightnessPage.g.cpp"
#endif

namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;
namespace xc = winrt::Microsoft::UI::Xaml::Controls;

// One second in 100 ns ticks, the unit of TimeSpan.
constexpr std::int64_t kPollIntervalTicks = 10'000'000;

// Monitor percent range of a calibration point, as the core accepts it.
constexpr int kMinPercent = 1;
constexpr int kMaxPercent = 100;

using telaviva::host::loc;
using telaviva::host::utf8;

// Fills the printf-style %d placeholders of a resource string in order. %% is a literal percent sign.
std::wstring fillInts(std::wstring_view text, std::initializer_list<int> values)
{
    std::wstring out;
    auto next = values.begin();
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == L'%' && i + 1 < text.size()) {
            if (text[i + 1] == L'd' && next != values.end()) {
                out += std::to_wstring(*next);
                ++next;
                ++i;
                continue;
            }
            if (text[i + 1] == L'%') {
                out += L'%';
                ++i;
                continue;
            }
        }
        out += text[i];
    }
    return out;
}

bool isSaved(const std::vector<telaviva::host::CurvePointView>& points, int monitor)
{
    return std::any_of(points.begin(), points.end(),
        [monitor](const telaviva::host::CurvePointView& point) { return point.monitor == monitor; });
}

// The first of 25, 50, 75 and 100 not saved yet, else the first whole percent not saved.
int defaultAddPercent(const std::vector<telaviva::host::CurvePointView>& points)
{
    for (const int candidate : { 25, 50, 75, 100 }) {
        if (!isSaved(points, candidate)) {
            return candidate;
        }
    }
    for (int candidate = kMinPercent; candidate <= kMaxPercent; ++candidate) {
        if (!isSaved(points, candidate)) {
            return candidate;
        }
    }
    return 25;
}

// Add is refused for a percent that is already saved and once the curve is full.
bool canAddPoint(const std::vector<telaviva::host::CurvePointView>& points, int monitor)
{
    return !isSaved(points, monitor) && points.size() < telaviva::AmbientCurve::kMaxPoints;
}

// A missing or unknown value reads as not calibrated, as on macOS.
std::string statusKey(const std::string& follow)
{
    if (follow == "eligible") {
        return "ambient.status.eligible";
    }
    if (follow == "unsupported") {
        return "ambient.status.unsupported";
    }
    if (follow == "unstable") {
        return "ambient.status.unstable";
    }
    return "ambient.status.uncalibrated";
}

// Follow status dot: calibrated is positive, an unstable identity warns, and the other states are neutral.
telaviva::host::StatusKind followKind(const std::string& follow)
{
    if (follow == "eligible") {
        return telaviva::host::StatusKind::Ok;
    }
    if (follow == "unstable") {
        return telaviva::host::StatusKind::Warning;
    }
    return telaviva::host::StatusKind::Neutral;
}

// Sensor status dot: following is positive, a fallback warns, and the other states are neutral.
telaviva::host::StatusKind sensorKind(const std::string& sensorFollow)
{
    if (sensorFollow == "following") {
        return telaviva::host::StatusKind::Ok;
    }
    if (sensorFollow == "fallback") {
        return telaviva::host::StatusKind::Warning;
    }
    return telaviva::host::StatusKind::Neutral;
}

// An empty or unknown reason reads as unknown.
std::string unavailableKey(const std::string& reason)
{
    if (reason == "noBuiltInDisplay" || reason == "brightnessNotAdjustable" || reason == "apiUnavailable" ||
        reason == "displayOffline") {
        return "ambient.unavailable." + reason;
    }
    return "ambient.unavailable.unknown";
}

// Maps the controller's stable notice keys to the resource keys. Empty for an unknown key.
std::string_view noticeKey(const std::string& notice)
{
    if (notice == "builtInUnreadable") {
        return "calibration.notice.builtInUnreadable";
    }
    if (notice == "builtInWriteFailed") {
        return "calibration.notice.builtInWriteFailed";
    }
    if (notice == "builtInUnavailable") {
        return "calibration.notice.builtInUnavailable";
    }
    if (notice == "autoBrightnessUnknown") {
        return "calibration.notice.autoUnknown";
    }
    if (notice == "autoBrightnessNotChanged") {
        return "calibration.notice.autoNotChanged";
    }
    if (notice == "recoveryFailed") {
        return "calibration.notice.recoveryFailed";
    }
    if (notice == "protectionActive") {
        return "calibration.notice.protectionActive";
    }
    if (notice == "monitorRecoveryGaveUp") {
        return "calibration.notice.monitorRecoveryGaveUp";
    }
    return {};
}

// The source the two switches of the snapshot describe.
telaviva::BrightnessSource currentSource(const telaviva::Snapshot& snapshot)
{
    return telaviva::brightnessSourceFor(snapshot.settings.ambient_follow_enabled, snapshot.settings.sensors.brightnessEnabled);
}

// The choices of the source list, in order: Off, the Laptop screen when it is offered, and Sensor.
std::vector<telaviva::BrightnessSource> sourceChoicesFor(bool laptopAvailable, telaviva::BrightnessSource current)
{
    std::vector<telaviva::BrightnessSource> choices{ telaviva::BrightnessSource::Off };
    if (telaviva::laptopScreenOffered(laptopAvailable, current)) {
        choices.push_back(telaviva::BrightnessSource::LaptopScreen);
    }
    choices.push_back(telaviva::BrightnessSource::Sensor);
    return choices;
}

winrt::hstring sourceLabel(telaviva::BrightnessSource source)
{
    switch (source) {
    case telaviva::BrightnessSource::Off:
        return loc("ambient.source.off");
    case telaviva::BrightnessSource::LaptopScreen:
        return loc("ambient.source.laptop");
    case telaviva::BrightnessSource::Sensor:
        break;
    }
    return loc("ambient.source.sensor");
}

// The status line text of a monitor on the sensor source. An empty key reads as not configured.
winrt::hstring sensorStatusText(const telaviva::MonitorSnapshot& monitor)
{
    const std::string key = telaviva::sensorBrightnessStatusKey(monitor.sensorFollow, monitor.followActive);
    const std::string_view view = key.empty() ? std::string_view{ "ambient.sensorStatus.notConfigured" } : std::string_view{ key };
    return loc(view);
}

// The text of one point: "<value> → <brightness>%", with the value as the sensor reports it.
winrt::hstring pointText(const telaviva::SensorCurvePoint& point, const std::string& locale)
{
    std::wstring text = telaviva::host::fillPlaceholder(telaviva::host::Str("ambient.sensor.point"), L"{0}",
        telaviva::host::formatSensorNumber(point.value, locale));
    text = telaviva::host::fillPlaceholder(text, L"{1}", std::to_wstring(static_cast<int>(std::lround(point.brightness))));
    return winrt::hstring{ text };
}

}  // namespace

namespace winrt::TelaViva::implementation
{
    AutomaticBrightnessPage::AutomaticBrightnessPage()
    {
        InitializeComponent();
        Loaded([this](auto const&, auto const&) {
            startPolling();
            // Programmatic focus on the first control, so arriving from the navigation pane lands in the page.
            if (sourceBox_) {
                static_cast<void>(sourceBox_.Focus(xaml::FocusState::Programmatic));
            }
        });
        Unloaded([this](auto const&, auto const&) {
            if (poll_) {
                poll_.Stop();
            }
            // Leaving the tab ends a calibration, as on macOS.
            EndCalibration(telaviva::CalibrationEndReason::LeftTab);
        });
        RefreshStrings();
    }

    void AutomaticBrightnessPage::SetHost(telaviva::host::ISettingsHost* host)
    {
        host_ = host;
    }

    void AutomaticBrightnessPage::SetOnOpenSensors(std::function<void()> callback)
    {
        onOpenSensors_ = std::move(callback);
    }

    void AutomaticBrightnessPage::RefreshStrings()
    {
        PageTitle().Text(loc("settings.tab.ambient"));

        // Rebuilt rather than edited in place, as the General page does.
        RowsPanel().Children().Clear();
        const telaviva::Snapshot snapshot = host_ ? host_->latestSnapshot() : telaviva::Snapshot{};
        const telaviva::host::LaptopStatus laptop = host_ ? host_->laptopStatus() : telaviva::host::LaptopStatus{};
        const telaviva::host::CalibrationView view = host_ ? host_->calibrationView() : telaviva::host::CalibrationView{};
        builtRevision_ = snapshot.revision;
        layoutSignature_.clear();

        const telaviva::BrightnessSource source = currentSource(snapshot);
        builtSource_ = source;
        builtLaptopAvailable_ = laptop.available;
        sourceChoices_ = sourceChoicesFor(laptop.available, source);

        // The source choice: Off, the Laptop screen when it is offered, and Sensor. The handler is attached after the
        // selection is set, so building the page does not write a source.
        sourceBox_ = xc::ComboBox{};
        xaml::Automation::AutomationProperties::SetName(sourceBox_, loc("ambient.source.title"));
        for (const telaviva::BrightnessSource choice : sourceChoices_) {
            sourceBox_.Items().Append(winrt::box_value(sourceLabel(choice)));
        }
        const auto selected = std::find(sourceChoices_.begin(), sourceChoices_.end(), source);
        sourceBox_.SelectedIndex(static_cast<int>(selected - sourceChoices_.begin()));
        sourceBox_.SelectionChanged([this](auto const& sender, auto const&) {
            if (!host_) {
                return;
            }
            const int index = sender.as<xc::ComboBox>().SelectedIndex();
            if (index < 0 || index >= static_cast<int>(sourceChoices_.size())) {
                return;
            }
            const telaviva::BrightnessSource chosen = sourceChoices_[static_cast<std::size_t>(index)];
            if (chosen != currentSource(host_->latestSnapshot())) {
                setSource(chosen);
            }
        });
        RowsPanel().Children().Append(
            telaviva::host::MakeSettingRow(L"sun", loc("ambient.source.title"), loc("ambient.source.help"), sourceBox_));

        availabilityBar_ = xc::InfoBar{};
        availabilityBar_.IsClosable(false);
        availabilityBar_.IsOpen(false);
        RowsPanel().Children().Append(availabilityBar_);

        RowsPanel().Children().Append(telaviva::host::MakeSectionHeader(loc("ambient.monitors.title"), false));
        monitorsPanel_ = xc::StackPanel{};
        monitorsPanel_.Spacing(12);
        RowsPanel().Children().Append(monitorsPanel_);

        // The notice is not per monitor, so it sits once under the list. It is never auto-dismissed.
        noticeBar_ = xc::InfoBar{};
        noticeBar_.Severity(xc::InfoBarSeverity::Warning);
        noticeBar_.IsClosable(false);
        noticeBar_.IsOpen(false);
        RowsPanel().Children().Append(noticeBar_);

        updateAvailability(laptop, source);
        updateNotice();
        buildMonitors(snapshot, laptop, view, layoutSignature(snapshot, laptop, view));
        updateSensorReadings(snapshot);
    }

    void AutomaticBrightnessPage::EndCalibration(telaviva::CalibrationEndReason reason)
    {
        if (host_ && host_->calibrationView().active) {
            host_->endCalibration(reason);
        }
    }

    void AutomaticBrightnessPage::EndSensorPoint()
    {
        if (sensorPoint_) {
            winrt::get_self<winrt::TelaViva::implementation::SensorPointDialog>(sensorPoint_)->EndSession();
        }
    }

    void AutomaticBrightnessPage::startPolling()
    {
        if (!poll_) {
            poll_ = DispatcherQueue().CreateTimer();
            poll_.Interval(winrt::Windows::Foundation::TimeSpan{ kPollIntervalTicks });
            poll_.Tick([this](auto const&, auto const&) { onPoll(); });
        }
        poll_.Start();
    }

    void AutomaticBrightnessPage::onPoll()
    {
        if (!host_) {
            return;
        }
        const telaviva::Snapshot snapshot = host_->latestSnapshot();
        if (builtRevision_ == 0 && snapshot.revision != 0) {
            // Built before the first snapshot arrived, so the controls hold placeholder values.
            RefreshStrings();
            return;
        }
        const telaviva::host::LaptopStatus laptop = host_->laptopStatus();
        // The source list depends on the source and on the Laptop screen's availability, so a change of either rebuilds the page.
        if (currentSource(snapshot) != builtSource_ || laptop.available != builtLaptopAvailable_) {
            RefreshStrings();
            return;
        }
        const telaviva::host::CalibrationView view = host_->calibrationView();
        // Keeps the last notice: the controller clears it only when the next calibration starts.
        if (view.notice) {
            lastNotice_ = view.notice;
        }
        updateAvailability(laptop, builtSource_);
        updateNotice();
        std::string signature = layoutSignature(snapshot, laptop, view);
        if (signature != layoutSignature_) {
            buildMonitors(snapshot, laptop, view, std::move(signature));
        }
        // After any rebuild, so the reading lines always belong to the rows on the page.
        updateSensorReadings(snapshot);
    }

    void AutomaticBrightnessPage::setSource(telaviva::BrightnessSource source)
    {
        if (!host_) {
            return;
        }
        const telaviva::Snapshot snapshot = host_->latestSnapshot();
        const telaviva::BrightnessSwitches switches =
            telaviva::brightnessSwitchesFor(source, snapshot.settings.ambient_follow_enabled);
        telaviva::SensorSettings sensors = snapshot.settings.sensors;
        sensors.brightnessEnabled = switches.sensorBrightnessEnabled;
        // One command carries both switches and the whole sensors object, so the source changes in one step.
        host_->submit(telaviva::buildBrightnessSourcePayload(switches.ambientFollowEnabled, sensors));
    }

    void AutomaticBrightnessPage::updateAvailability(const telaviva::host::LaptopStatus& laptop, telaviva::BrightnessSource source)
    {
        // The bar explains the Laptop screen choice, so it is shown only while that source is set and the screen is unavailable.
        if (laptop.available || source != telaviva::BrightnessSource::LaptopScreen) {
            availabilityBar_.IsOpen(false);
            return;
        }
        // No built-in display is a fact about the machine, so it informs rather than warns.
        availabilityBar_.Severity(laptop.reason == "noBuiltInDisplay" ? xc::InfoBarSeverity::Informational
                                                                       : xc::InfoBarSeverity::Warning);
        availabilityBar_.Message(loc(unavailableKey(laptop.reason)));
        availabilityBar_.IsOpen(true);
    }

    void AutomaticBrightnessPage::updateNotice()
    {
        const std::string_view key = lastNotice_ ? noticeKey(*lastNotice_) : std::string_view{};
        if (key.empty()) {
            noticeBar_.IsOpen(false);
            return;
        }
        noticeBar_.Message(loc(key));
        noticeBar_.IsOpen(true);
    }

    std::string AutomaticBrightnessPage::layoutSignature(const telaviva::Snapshot& snapshot,
                                                         const telaviva::host::LaptopStatus& laptop,
                                                         const telaviva::host::CalibrationView& view)
    {
        std::string signature = laptop.available ? "available\n" : "unavailable\n";
        signature += std::to_string(static_cast<int>(currentSource(snapshot))) + '\n';
        // The active point changes its row, because Remove is disabled while it is calibrated.
        if (view.active) {
            signature += view.monitorId + '#' + std::to_string(view.point) + '\n';
        }
        for (const auto& monitor : snapshot.monitors) {
            // Only whether the brightness is known is part of the layout: it enables "Use the current light", not the value.
            signature += monitor.id + '\n' + monitor.name + '\n' + monitor.follow + '\n' + monitor.followActive + '\n' +
                         monitor.sensorFollow + '\n' + (host_->monitorBrightnessPercent(monitor.id) ? "known\n" : "unknown\n");
            for (const auto& point : host_->curvePoints(monitor.id)) {
                signature += std::to_string(point.monitor) + ':' +
                             std::to_string(static_cast<int>(std::lround(point.builtin))) + ';';
            }
            signature.push_back('\n');
        }
        // The sensors, and each monitor's sensor and points, decide the sensor rows.
        signature += telaviva::buildSensorSettingsJson(snapshot.settings.sensors);
        return signature;
    }

    void AutomaticBrightnessPage::buildMonitors(const telaviva::Snapshot& snapshot,
                                                const telaviva::host::LaptopStatus& laptop,
                                                const telaviva::host::CalibrationView& view,
                                                std::string signature)
    {
        layoutSignature_ = std::move(signature);
        monitorsPanel_.Children().Clear();
        // The reading lines belong to the rows that are being removed.
        sensorReadings_.clear();
        if (builtSource_ == telaviva::BrightnessSource::Sensor) {
            buildSensorMonitors(snapshot);
            return;
        }
        if (snapshot.monitors.empty()) {
            monitorsPanel_.Children().Append(telaviva::host::MakeCaption(loc("ambient.monitors.none")));
            return;
        }

        for (const auto& monitor : snapshot.monitors) {
            const winrt::hstring name = utf8(monitor.name.empty() ? monitor.id : monitor.name);
            // Off shows the monitors as plain rows: no source is following them, so no follow status applies.
            if (builtSource_ == telaviva::BrightnessSource::Off) {
                monitorsPanel_.Children().Append(telaviva::host::MakeSettingRow(L"monitor", name, winrt::hstring{}, nullptr));
                continue;
            }
            // An unsupported or unstable monitor cannot be matched to a Laptop level, and an unavailable Laptop
            // offers none to match, so the calibration rows stay out. Such a monitor then shows as a plain row,
            // without an expander.
            const xaml::FrameworkElement statusLine =
                telaviva::host::MakeStatusLine(followKind(monitor.follow), loc(statusKey(monitor.follow)), true);

            std::vector<xaml::FrameworkElement> children;
            if (laptop.available && monitor.follow != "unsupported" && monitor.follow != "unstable") {
                children = buildCalibrationRows(monitor.id, view);
            }
            if (children.empty()) {
                monitorsPanel_.Children().Append(
                    telaviva::host::MakeSettingRow(L"monitor", name, winrt::hstring{}, nullptr, statusLine));
                continue;
            }
            monitorsPanel_.Children().Append(makeMonitorExpander(monitor.id, name, statusLine, children));
        }
    }

    xaml::FrameworkElement AutomaticBrightnessPage::makeMonitorExpander(
        const std::string& monitorId, const winrt::hstring& name, const xaml::FrameworkElement& statusLine,
        const std::vector<xaml::FrameworkElement>& children)
    {
        const xaml::FrameworkElement expander = telaviva::host::MakeSettingExpander(L"monitor", name, statusLine, children);
        // Applied before the handlers are attached, so restoring the saved state does not rewrite the set.
        const auto expanderControl = expander.as<xc::Expander>();
        expanderControl.IsExpanded(collapsedMonitors_.count(monitorId) == 0);
        expanderControl.Expanding([this, monitorId](auto const&, auto const&) { collapsedMonitors_.erase(monitorId); });
        expanderControl.Collapsed([this, monitorId](auto const&, auto const&) { collapsedMonitors_.insert(monitorId); });
        return expander;
    }

    void AutomaticBrightnessPage::buildSensorMonitors(const telaviva::Snapshot& snapshot)
    {
        const telaviva::SensorSettings& sensors = snapshot.settings.sensors;
        const std::vector<telaviva::SensorItem> numeric = telaviva::sensorsOfKind(sensors, telaviva::SensorKind::Numeric);
        if (numeric.empty()) {
            // Without a light sensor there is nothing to map, so the page says so and links to the Sensors page.
            monitorsPanel_.Children().Append(telaviva::host::MakeCaption(loc("ambient.sensor.noSensor")));
            monitorsPanel_.Children().Append(makeAddSensorLink());
            return;
        }
        if (snapshot.monitors.empty()) {
            monitorsPanel_.Children().Append(telaviva::host::MakeCaption(loc("ambient.monitors.none")));
            return;
        }

        for (const auto& monitor : snapshot.monitors) {
            const winrt::hstring name = utf8(monitor.name.empty() ? monitor.id : monitor.name);
            // A monitor whose brightness cannot follow a sensor is listed with its reason and gets no sensor rows.
            if (monitor.follow == "unsupported" || monitor.follow == "unstable") {
                const xaml::FrameworkElement reason =
                    telaviva::host::MakeStatusLine(followKind(monitor.follow), loc(statusKey(monitor.follow)), true);
                monitorsPanel_.Children().Append(telaviva::host::MakeSettingRow(L"monitor", name, winrt::hstring{}, nullptr, reason));
                continue;
            }
            const xaml::FrameworkElement statusLine =
                telaviva::host::MakeStatusLine(sensorKind(monitor.sensorFollow), sensorStatusText(monitor), true);
            monitorsPanel_.Children().Append(
                makeMonitorExpander(monitor.id, name, statusLine, buildSensorRows(monitor.id, sensors, numeric)));
        }
    }

    std::vector<xaml::FrameworkElement> AutomaticBrightnessPage::buildSensorRows(
        const std::string& monitorId, const telaviva::SensorSettings& sensors, const std::vector<telaviva::SensorItem>& numeric)
    {
        std::optional<std::string> chosen;
        const auto monitor = sensors.monitors.find(monitorId);
        if (monitor != sensors.monitors.end()) {
            chosen = monitor->second.sensorId;
        }

        // The sensor picker: None first, then the numeric sensors by name. The handler is attached after the selection is set.
        xc::ComboBox picker;
        picker.Items().Append(winrt::box_value(loc("sensors.none")));
        int selected = 0;
        for (std::size_t i = 0; i < numeric.size(); ++i) {
            picker.Items().Append(winrt::box_value(utf8(numeric[i].name)));
            if (chosen && *chosen == numeric[i].id) {
                selected = static_cast<int>(i) + 1;
            }
        }
        picker.SelectedIndex(selected);
        xaml::Automation::AutomationProperties::SetName(picker, loc("ambient.sensor.picker"));
        picker.SelectionChanged([this, monitorId, numeric](auto const& sender, auto const&) {
            const int index = sender.as<xc::ComboBox>().SelectedIndex();
            if (index < 0 || index > static_cast<int>(numeric.size())) {
                return;
            }
            const std::optional<std::string> sensorId = index == 0
                ? std::nullopt
                : std::optional<std::string>{ numeric[static_cast<std::size_t>(index) - 1].id };
            setMonitorSensor(monitorId, sensorId);
        });

        std::vector<xaml::FrameworkElement> rows;
        // The reading line sits under the picker's header. It is collapsed until a sensor is chosen, and its text is set by updateSensorReadings.
        xc::TextBlock readingText{ nullptr };
        rows.push_back(telaviva::host::MakeChildRow(loc("ambient.sensor.picker"), winrt::hstring{}, picker, nullptr, &readingText));
        if (chosen) {
            sensorReadings_.push_back(SensorReadingLine{ monitorId, *chosen, readingText });
        }
        // The points title opens the list, one row per point follows, and the add row closes it.
        rows.push_back(telaviva::host::MakeChildRow(loc("ambient.sensor.points"), winrt::hstring{}, nullptr));
        const std::vector<telaviva::SensorCurvePoint> points =
            chosen ? telaviva::sensorCurveFor(sensors, monitorId, *chosen) : std::vector<telaviva::SensorCurvePoint>{};
        for (const telaviva::SensorCurvePoint& point : points) {
            rows.push_back(buildSensorPointRow(monitorId, *chosen, point));
        }
        // "Use the current light" needs the monitor's brightness, which the session remembers for Cancel. Without it the action is off.
        const bool brightnessKnown = host_ && host_->monitorBrightnessPercent(monitorId).has_value();
        rows.push_back(buildSensorAddRow(monitorId, chosen, points.size(), brightnessKnown));
        return rows;
    }

    xaml::FrameworkElement AutomaticBrightnessPage::buildSensorPointRow(const std::string& monitorId, const std::string& sensorId,
                                                                        const telaviva::SensorCurvePoint& point)
    {
        const std::string locale = host_ ? host_->latestSnapshot().settings.locale : std::string{};
        const winrt::hstring title = pointText(point, locale);
        const std::wstring valueText = telaviva::host::formatSensorNumber(point.value, locale);

        // Edit opens the dialog prefilled with this point. Save matches the point by its stored value, not by the rounded text.
        const winrt::hstring editTitle = loc("ambient.sensor.edit");
        xc::Button editButton;
        editButton.Content(winrt::box_value(editTitle));
        std::wstring editName = loc("sensorPoint.editTitle").c_str();
        editName += L" " + valueText;
        xaml::Automation::AutomationProperties::SetName(editButton, winrt::hstring{ editName });
        editButton.Click([this, monitorId, sensorId, point](auto const&, auto const&) {
            showSensorPointDialog(monitorId, sensorId, false, point);
        });

        const winrt::hstring removeTitle = loc("calibration.remove");
        xc::Button removeButton;
        removeButton.Content(winrt::box_value(removeTitle));
        std::wstring removeName = removeTitle.c_str();
        removeName += L" " + valueText;
        xaml::Automation::AutomationProperties::SetName(removeButton, winrt::hstring{ removeName });
        const double value = point.value;
        removeButton.Click([this, monitorId, sensorId, value](auto const&, auto const&) {
            removeSensorPoint(monitorId, sensorId, value);
        });

        xc::StackPanel controls;
        controls.Orientation(xc::Orientation::Horizontal);
        controls.Spacing(8);
        controls.Children().Append(editButton);
        controls.Children().Append(removeButton);
        return telaviva::host::MakeChildRow(title, winrt::hstring{}, controls);
    }

    xaml::FrameworkElement AutomaticBrightnessPage::buildSensorAddRow(const std::string& monitorId,
                                                                      const std::optional<std::string>& sensorId, std::size_t pointCount,
                                                                      bool brightnessKnown)
    {
        xc::Button useLight;
        useLight.Content(winrt::box_value(loc("ambient.sensor.useLight")));
        useLight.IsEnabled(sensorId.has_value() && brightnessKnown);
        useLight.Click([this, monitorId, sensorId](auto const&, auto const&) {
            if (sensorId) {
                showSensorPointDialog(monitorId, *sensorId, true);
            }
        });

        xc::Button addValue;
        addValue.Content(winrt::box_value(loc("ambient.sensor.addValue")));
        addValue.IsEnabled(sensorId.has_value() && pointCount < telaviva::kMaxCurvePoints);
        addValue.Click([this, monitorId, sensorId](auto const&, auto const&) {
            if (sensorId) {
                showSensorPointDialog(monitorId, *sensorId, false);
            }
        });

        xc::StackPanel controls;
        controls.Orientation(xc::Orientation::Horizontal);
        controls.Spacing(8);
        controls.Children().Append(useLight);
        controls.Children().Append(addValue);
        return telaviva::host::MakeChildRow(winrt::hstring{}, winrt::hstring{}, controls);
    }

    xaml::FrameworkElement AutomaticBrightnessPage::makeAddSensorLink()
    {
        xc::HyperlinkButton link;
        link.Content(winrt::box_value(loc("sensors.openPage")));
        link.Click([this](auto const&, auto const&) {
            if (onOpenSensors_) {
                onOpenSensors_();
            }
        });
        return link;
    }

    void AutomaticBrightnessPage::updateSensorReadings(const telaviva::Snapshot& snapshot)
    {
        const std::string& locale = snapshot.settings.locale;
        for (const SensorReadingLine& reading : sensorReadings_) {
            const telaviva::SensorReadingView view =
                telaviva::sensorReadingView(telaviva::findSensorValue(snapshot.sensors.values, reading.sensorId));
            std::wstring text;
            if (view.showsNumber) {
                text = telaviva::host::fillPlaceholder(std::wstring(loc("ambient.sensor.reading").c_str()), L"{0}",
                    telaviva::host::formatSensorNumber(view.number, locale));
            } else {
                // The status text the Sensors page shows: waiting, offline or invalid.
                telaviva::SensorValueSnapshot shown;
                shown.status = view.status;
                text = telaviva::host::sensorValueText(shown, telaviva::SensorKind::Numeric, locale);
            }
            reading.text.Text(winrt::hstring{ text });
            reading.text.Visibility(xaml::Visibility::Visible);
        }
    }

    void AutomaticBrightnessPage::setMonitorSensor(const std::string& monitorId, const std::optional<std::string>& sensorId)
    {
        if (!host_) {
            return;
        }
        telaviva::SensorSettings sensors = host_->latestSnapshot().settings.sensors;
        telaviva::setMonitorSensor(sensors, monitorId, sensorId);
        host_->submit(telaviva::buildSensorsPayload(sensors));
    }

    void AutomaticBrightnessPage::removeSensorPoint(const std::string& monitorId, const std::string& sensorId, double value)
    {
        if (!host_) {
            return;
        }
        telaviva::SensorSettings sensors = host_->latestSnapshot().settings.sensors;
        if (telaviva::removeSensorCurvePoint(sensors, monitorId, sensorId, value)) {
            host_->submit(telaviva::buildSensorsPayload(sensors));
        }
    }

    void AutomaticBrightnessPage::showSensorPointDialog(const std::string& monitorId, const std::string& sensorId, bool currentLight,
                                                        std::optional<telaviva::SensorCurvePoint> editing)
    {
        if (!host_) {
            return;
        }
        auto dialog = winrt::make<winrt::TelaViva::implementation::SensorPointDialog>();
        winrt::get_self<winrt::TelaViva::implementation::SensorPointDialog>(dialog)->Start(host_, monitorId, sensorId, currentLight, editing);
        dialog.XamlRoot(XamlRoot());
        sensorPoint_ = dialog;
        dialog.ShowAsync();
    }

    std::vector<xaml::FrameworkElement> AutomaticBrightnessPage::buildCalibrationRows(const std::string& monitorId,
                                                                                      const telaviva::host::CalibrationView& view)
    {
        std::vector<telaviva::host::CurvePointView> points = host_->curvePoints(monitorId);
        std::sort(points.begin(), points.end(),
            [](const telaviva::host::CurvePointView& a, const telaviva::host::CurvePointView& b) {
                return a.monitor < b.monitor;
            });

        // The points title opens the list and the add row closes it.
        std::vector<xaml::FrameworkElement> rows;
        rows.push_back(telaviva::host::MakeChildRow(loc("calibration.points.title"), loc("calibration.minPoints"), nullptr));
        for (const auto& point : points) {
            rows.push_back(buildPointRow(monitorId, point, view));
        }
        rows.push_back(buildAddRow(monitorId, points));
        return rows;
    }

    xaml::FrameworkElement AutomaticBrightnessPage::buildPointRow(const std::string& monitorId,
                                                                  const telaviva::host::CurvePointView& point,
                                                                  const telaviva::host::CalibrationView& view)
    {
        const int monitorPercent = point.monitor;
        const int builtinPercent = static_cast<int>(std::lround(point.builtin));
        const bool calibrating = view.active && view.monitorId == monitorId && view.point == monitorPercent;

        const winrt::hstring title{ fillInts(telaviva::host::Str("calibration.point.row"), { monitorPercent, builtinPercent }) };

        const winrt::hstring recalibrate = loc("calibration.recalibrate");
        xc::Button calibrateButton;
        calibrateButton.Content(winrt::box_value(recalibrate));
        std::wstring calibrateName = recalibrate.c_str();
        calibrateName += L" " + std::to_wstring(monitorPercent) + L"%";
        xaml::Automation::AutomationProperties::SetName(calibrateButton, winrt::hstring{ calibrateName });
        calibrateButton.Click([this, monitorId, monitorPercent](auto const&, auto const&) {
            startCalibration(monitorId, monitorPercent);
        });

        const winrt::hstring removeTitle = loc("calibration.remove");
        xc::Button removeButton;
        removeButton.Content(winrt::box_value(removeTitle));
        removeButton.IsEnabled(!calibrating);
        std::wstring removeName = removeTitle.c_str();
        removeName += L" " + std::to_wstring(monitorPercent) + L"%";
        xaml::Automation::AutomationProperties::SetName(removeButton, winrt::hstring{ removeName });
        removeButton.Click([this, monitorId, monitorPercent](auto const&, auto const&) {
            if (host_) {
                host_->removeCalibrationPoint(monitorId, monitorPercent);
            }
        });

        xc::StackPanel controls;
        controls.Orientation(xc::Orientation::Horizontal);
        controls.Spacing(8);
        controls.Children().Append(calibrateButton);
        controls.Children().Append(removeButton);
        return telaviva::host::MakeChildRow(title, winrt::hstring{}, controls);
    }

    xaml::FrameworkElement AutomaticBrightnessPage::buildAddRow(const std::string& monitorId,
                                                                const std::vector<telaviva::host::CurvePointView>& points)
    {
        const int initial = defaultAddPercent(points);
        const telaviva::host::UnitNumberBox number = telaviva::host::MakeNumberBox(
            static_cast<double>(kMinPercent), static_cast<double>(kMaxPercent), static_cast<double>(initial), 1.0, L"%");
        xc::NumberBox box = number.box;
        // The helper leaves LargeChange to the caller; this page has always used 10.
        box.LargeChange(10.0);
        xaml::Automation::AutomationProperties::SetName(box, loc("calibration.add.label"));

        xc::Button addButton;
        addButton.Content(winrt::box_value(loc("calibration.add.button")));
        addButton.Style(xaml::Application::Current().Resources()
                            .Lookup(winrt::box_value(winrt::hstring{ L"AccentButtonStyle" }))
                            .as<xaml::Style>());
        addButton.IsEnabled(canAddPoint(points, initial));
        box.ValueChanged([this, monitorId, addButton](xc::NumberBox const&, xc::NumberBoxValueChangedEventArgs const& args) {
            const double value = args.NewValue();
            if (std::isnan(value) || !host_) {
                return;
            }
            addButton.IsEnabled(canAddPoint(host_->curvePoints(monitorId), static_cast<int>(std::lround(value))));
        });

        addButton.Click([this, monitorId, box](auto const&, auto const&) {
            const double value = box.Value();
            if (std::isnan(value)) {
                return;
            }
            startCalibration(monitorId, static_cast<int>(std::lround(value)));
        });

        xc::StackPanel controls;
        controls.Orientation(xc::Orientation::Horizontal);
        controls.Spacing(12);
        controls.Children().Append(number.element);
        controls.Children().Append(addButton);
        return telaviva::host::MakeChildRow(loc("calibration.add.label"), winrt::hstring{}, controls);
    }

    void AutomaticBrightnessPage::startCalibration(const std::string& monitorId, int point)
    {
        if (!host_) {
            return;
        }
        // A new calibration clears the last notice. The controller raises one again only if this start fails.
        lastNotice_.reset();
        host_->beginCalibration(monitorId, point);
        const telaviva::host::CalibrationView view = host_->calibrationView();
        if (view.notice) {
            lastNotice_ = view.notice;
        }
        updateNotice();
        if (view.active) {
            showCalibrationDialog(point);
        }
    }

    void AutomaticBrightnessPage::showCalibrationDialog(int point)
    {
        auto dialog = winrt::make<winrt::TelaViva::implementation::CalibrationDialog>();
        winrt::get_self<winrt::TelaViva::implementation::CalibrationDialog>(dialog)->Start(host_, point);
        dialog.XamlRoot(XamlRoot());
        // The dialog ends the calibration itself: Done saves first, and Cancel, Escape or a close discards.
        dialog.ShowAsync();
    }
}
