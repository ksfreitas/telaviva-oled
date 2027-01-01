// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#pragma once
#include "AutomaticBrightnessPage.g.h"
#include "pch.h"
#include <winrt/TelaViva.h>

#include "Host/SettingsHost.h"
#include "Platform/SensorSettings.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace winrt::TelaViva::implementation
{
    struct AutomaticBrightnessPage : AutomaticBrightnessPageT<AutomaticBrightnessPage>
    {
        AutomaticBrightnessPage();

        // Implementation-only: not part of the IDL, reached through get_self.
        void SetHost(telaviva::host::ISettingsHost* host);
        // Implementation-only: the "Add a sensor" link calls it to show the Sensors page.
        void SetOnOpenSensors(std::function<void()> callback);
        // Rebuilds the rows from Str() and keeps the last notice.
        void RefreshStrings();
        // Ends an active calibration with the given reason. Does nothing when none is active, so each end runs once.
        void EndCalibration(telaviva::CalibrationEndReason reason);
        // Ends an open sensor point session as a cancel, so the monitor gets its brightness back. Does nothing when none is open.
        void EndSensorPoint();

    private:
        // Starts a calibration at a monitor percent and shows its dialog when the controller accepted it.
        void startCalibration(const std::string& monitorId, int point);
        void showCalibrationDialog(int point);
        void startPolling();
        void onPoll();
        // Writes the Laptop following switch and the sensors object in one command, for the chosen source.
        void setSource(telaviva::BrightnessSource source);
        void updateAvailability(const telaviva::host::LaptopStatus& laptop, telaviva::BrightnessSource source);
        void updateNotice();
        // Everything that changes the monitor rows. The poll rebuilds them only when this changes, so a
        // half-typed value is not lost on every tick.
        std::string layoutSignature(const telaviva::Snapshot& snapshot, const telaviva::host::LaptopStatus& laptop,
                                    const telaviva::host::CalibrationView& view);
        void buildMonitors(const telaviva::Snapshot& snapshot, const telaviva::host::LaptopStatus& laptop,
                           const telaviva::host::CalibrationView& view, std::string signature);
        // The attached rows under one monitor's expander: the points title, a row per point, then the add row.
        std::vector<winrt::Microsoft::UI::Xaml::FrameworkElement> buildCalibrationRows(
            const std::string& monitorId, const telaviva::host::CalibrationView& view);
        winrt::Microsoft::UI::Xaml::FrameworkElement buildPointRow(const std::string& monitorId,
                                                                   const telaviva::host::CurvePointView& point,
                                                                   const telaviva::host::CalibrationView& view);
        winrt::Microsoft::UI::Xaml::FrameworkElement buildAddRow(const std::string& monitorId,
                                                                 const std::vector<telaviva::host::CurvePointView>& points);
        winrt::Microsoft::UI::Xaml::FrameworkElement makeMonitorExpander(
            const std::string& monitorId, const winrt::hstring& name, const winrt::Microsoft::UI::Xaml::FrameworkElement& statusLine,
            const std::vector<winrt::Microsoft::UI::Xaml::FrameworkElement>& children);

        // The sensor source: one row per eligible monitor, or the link to the Sensors page when there is no numeric sensor.
        void buildSensorMonitors(const telaviva::Snapshot& snapshot);
        std::vector<winrt::Microsoft::UI::Xaml::FrameworkElement> buildSensorRows(
            const std::string& monitorId, const telaviva::SensorSettings& sensors, const std::vector<telaviva::SensorItem>& numeric);
        winrt::Microsoft::UI::Xaml::FrameworkElement buildSensorPointRow(const std::string& monitorId, const std::string& sensorId,
                                                                         const telaviva::SensorCurvePoint& point);
        // The two buttons that add a point. Both are disabled without a chosen sensor; the value button also when the curve is full,
        // and "Use the current light" also while the monitor's brightness is unknown.
        winrt::Microsoft::UI::Xaml::FrameworkElement buildSensorAddRow(const std::string& monitorId,
                                                                       const std::optional<std::string>& sensorId, std::size_t pointCount,
                                                                       bool brightnessKnown);
        winrt::Microsoft::UI::Xaml::FrameworkElement makeAddSensorLink();
        // Sets the text of every reading line from the snapshot: the number, or the status text. Called on each poll; it
        // changes the text only, so the rows and the open picker stay as they are.
        void updateSensorReadings(const telaviva::Snapshot& snapshot);
        void setMonitorSensor(const std::string& monitorId, const std::optional<std::string>& sensorId);
        void removeSensorPoint(const std::string& monitorId, const std::string& sensorId, double value);
        // Opens the sensor point dialog. editing is the stored point to edit; none adds a point.
        void showSensorPointDialog(const std::string& monitorId, const std::string& sensorId, bool currentLight,
                                   std::optional<telaviva::SensorCurvePoint> editing = std::nullopt);

        telaviva::host::ISettingsHost* host_ = nullptr;
        // Revision the rows were built from; 0 until the first snapshot has arrived.
        std::uint64_t builtRevision_ = 0;
        // Layout the monitor rows were built for; see layoutSignature.
        std::string layoutSignature_;
        // The source the page was built for, and whether the Laptop screen was offered then. A change of either rebuilds the page.
        telaviva::BrightnessSource builtSource_ = telaviva::BrightnessSource::Off;
        bool builtLaptopAvailable_ = false;
        // The choices of the source list, in the order of its items.
        std::vector<telaviva::BrightnessSource> sourceChoices_;
        // The notice shown under the monitor list. Kept until the next calibration starts.
        std::optional<std::string> lastNotice_;
        // Monitors whose expander the user collapsed. Expanders start expanded and are rebuilt with the list,
        // so the state is kept here and applied after each build.
        std::set<std::string> collapsedMonitors_;
        std::function<void()> onOpenSensors_;
        // The reading line under the light sensor picker of each monitor that has a sensor chosen. The rows are rebuilt
        // with the page, which clears this list.
        struct SensorReadingLine {
            std::string monitorId;
            std::string sensorId;
            winrt::Microsoft::UI::Xaml::Controls::TextBlock text{ nullptr };
        };
        std::vector<SensorReadingLine> sensorReadings_;

        winrt::Microsoft::UI::Xaml::Controls::ComboBox sourceBox_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::InfoBar availabilityBar_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::StackPanel monitorsPanel_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::InfoBar noticeBar_{ nullptr };
        winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer poll_{ nullptr };
        // The sensor point dialog last opened, so the Settings window can end its session when it closes.
        winrt::TelaViva::SensorPointDialog sensorPoint_{ nullptr };
    };
}

namespace winrt::TelaViva::factory_implementation
{
    struct AutomaticBrightnessPage : AutomaticBrightnessPageT<AutomaticBrightnessPage, implementation::AutomaticBrightnessPage>
    {
    };
}
