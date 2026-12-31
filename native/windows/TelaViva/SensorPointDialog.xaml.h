// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#pragma once
#include "SensorPointDialog.g.h"
#include "pch.h"
#include "Host/SettingsHost.h"
#include "Platform/SensorPointSession.h"
#include "Platform/SensorSettings.h"

#include <memory>
#include <optional>
#include <string>

namespace winrt::TelaViva::implementation
{
    // Sensor point dialog, for one point of a monitor's curve for one sensor. The current-light mode opens the monitor's trial
    // session on open: the brightness slider moves the monitor, Save stores the sensor's current value with the chosen
    // brightness, and Cancel restores the brightness the monitor had. The typed mode takes a sensor value and a brightness,
    // and moves nothing. Opened for an existing point, it prefills that point and Save replaces it; saving a value that is
    // already on the curve otherwise replaces its brightness.
    struct SensorPointDialog : SensorPointDialogT<SensorPointDialog>
    {
        SensorPointDialog();

        // Implementation-only: not part of the IDL, reached through get_self. Titles the dialog for the mode and starts
        // the refresh. In the current-light mode it also opens the monitor's trial session. editing is the stored point the
        // typed mode edits; none adds a point.
        void Start(telaviva::host::ISettingsHost* host, const std::string& monitorId, const std::string& sensorId, bool currentLight,
                   std::optional<telaviva::SensorCurvePoint> editing = std::nullopt);
        // Ends a current-light session that is still open as a cancel: restores the remembered brightness, then ends the
        // sensor calibration. The Settings window calls it when it closes. Does nothing once the dialog has saved or closed.
        void EndSession();

    private:
        // Copies the sensor value and the Save state into the controls.
        void refresh();
        void stopTimer();

        telaviva::host::ISettingsHost* host_ = nullptr;
        std::string monitorId_;
        std::string sensorId_;
        bool currentLight_ = false;
        // The stored point the typed mode edits; empty when the dialog adds a point.
        std::optional<telaviva::SensorCurvePoint> editing_;
        // The trial session of the current-light mode, shared with the controller; empty in the typed mode.
        std::shared_ptr<telaviva::SensorPointSession> session_;
        // Set while the slider is written in code, so the write is not sent back to the monitor.
        bool suppress_ = false;
        winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer timer_{ nullptr };
    };
}

namespace winrt::TelaViva::factory_implementation
{
    struct SensorPointDialog : SensorPointDialogT<SensorPointDialog, implementation::SensorPointDialog>
    {
    };
}
