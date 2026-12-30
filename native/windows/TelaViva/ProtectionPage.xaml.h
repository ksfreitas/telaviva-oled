// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#pragma once
#include "ProtectionPage.g.h"
#include "pch.h"
#include "Host/SettingsHost.h"
#include "Platform/MonitoredDisplayRules.h"
#include "Platform/SensorSettings.h"
#include "Platform/SettingsModel.h"

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace winrt::TelaViva::implementation
{
    struct ProtectionPage : ProtectionPageT<ProtectionPage>
    {
        ProtectionPage();

        // Implementation-only: not part of the IDL, reached through get_self.
        void SetHost(telaviva::host::ISettingsHost* host);
        // Implementation-only: the "Open the Sensors page" link calls it to show the Sensors page.
        void SetOnOpenSensors(std::function<void()> callback);
        // Rebuilds the rows from Str() and keeps the current selections.
        void RefreshStrings();

    private:
        // Loads the rows once, when the host is set and the page is shown.
        void tryLoad();
        // The child rows under the presence switch: the presence source and, for a sensor source, the sensor and the absence wait.
        std::vector<winrt::Microsoft::UI::Xaml::FrameworkElement> buildPresenceChildRows(const telaviva::Snapshot& snapshot);
        // Applies one change to a fresh draft of the current settings and submits the full payload.
        void edit(const std::function<void(telaviva::SettingsDraft&)>& change);
        // Starts the one-second poll that keeps the monitor rows and the monitored display current.
        void startPolling();
        void onPoll();
        void buildMonitorRows(const telaviva::Snapshot& snapshot);
        // Rebuilds the monitored display picker when its choices change, and keeps its selection and the threshold in step.
        void fillMonitoredBox(const telaviva::Snapshot& snapshot);
        void syncMonitoredDisplay(const telaviva::Snapshot& snapshot);
        // Shows the presence threshold of the monitored display, or the global value when none resolves, and names that display under it.
        void refreshThreshold(const telaviva::Snapshot& snapshot);
        // Sets the keep-awake status line: off shows the disabled text, on shows the host's state.
        void updateKeepAwakeStatus(bool on);
        // Runs the keep-awake status refresh only while the switch is on and the page is loaded.
        void setKeepAwakeTimerRunning(bool running);
        // Sets the built-in option's enabled state from the built-in protection, and its notice caption from the host.
        void syncBuiltinOption(bool builtinProtected);

        telaviva::host::ISettingsHost* host_ = nullptr;
        // Index into the locale list for the return interval's number format: 0 auto, 1 en-US, 2 pt-BR.
        int localeIndex_ = 0;
        bool loaded_ = false;
        // Set while a control is written in code (combo box refill, slider clamp), so the write is not submitted.
        bool suppress_ = false;
        // Revision the rows were built from; 0 until the first snapshot has arrived.
        std::uint64_t builtRevision_ = 0;
        // Connected monitors (id and name) the monitor rows were built for.
        std::string monitorSignature_;
        // Choices of the monitored display picker, in the same order as its items.
        std::vector<telaviva::MonitoredDisplayItem> monitoredItems_;
        // Picker choices the picker was built for: built-in visibility and each monitor's id, name and usability.
        std::string monitoredPickerSignature_;
        // Display whose presence threshold the box shows; empty for the global value.
        std::string thresholdTarget_;
        // Whether the camera drives presence. The camera-only options are disabled when it does not. Set when the rows are built.
        bool cameraPresence_ = true;
        // Presence source and boolean sensors the rows were built for. A change rebuilds the page.
        std::string presenceSignature_;
        // Runs the "Open the Sensors page" link, which shows the Sensors page.
        std::function<void()> onOpenSensors_;

        // The presence switch is the first control of the page, which takes programmatic focus when the page is shown.
        winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch presenceSwitch_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::ComboBox monitoredBox_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::NumberBox thresholdBox_{ nullptr };
        // Names the display the threshold belongs to, under the threshold's description. refreshThreshold updates it.
        winrt::Microsoft::UI::Xaml::FrameworkElement thresholdCaption_{ nullptr };
        // The absence switch, editable only while presence protection is on. Its action and wait need it on as well.
        winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch lockSwitch_{ nullptr };
        // Action after a confirmed absence, and the wait before it. Both are editable only while presence protection and the absence switch are on.
        winrt::Microsoft::UI::Xaml::Controls::ComboBox absenceActionBox_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::NumberBox lockDelayBox_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::StackPanel monitorsPanel_{ nullptr };
        // The built-in screen's automatic brightness option. Usable only while that screen is protected; reset when the monitor rows are rebuilt.
        winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch builtinOptionToggle_{ nullptr };
        // The built-in notice under the option's card. Collapsed while there is no notice; reset with the option.
        winrt::Microsoft::UI::Xaml::FrameworkElement builtinNoticeCaption_{ nullptr };
        // Keep-awake status line under its switch, and the timer that refreshes it while the switch is on.
        winrt::Microsoft::UI::Xaml::FrameworkElement keepAwakeStatus_{ nullptr };
        winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer keepAwakeTimer_{ nullptr };
        winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer poll_{ nullptr };
    };
}

namespace winrt::TelaViva::factory_implementation
{
    struct ProtectionPage : ProtectionPageT<ProtectionPage, implementation::ProtectionPage>
    {
    };
}
