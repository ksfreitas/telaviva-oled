// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#pragma once
#include "SensorsPage.g.h"
#include "pch.h"
#include "Host/SettingsHost.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace winrt::TelaViva::implementation
{
    // The Sensors page: the Home Assistant server (connection switch, address, access token, test, removal) and the
    // sensors it lists. It edits settings.sensors through the host; the token goes only to the host's store.
    struct SensorsPage : SensorsPageT<SensorsPage>
    {
        SensorsPage();
        ~SensorsPage();

        // Implementation-only: not part of the IDL, reached through get_self.
        void SetHost(telaviva::host::ISettingsHost* host);
        // Rebuilds the rows from Str() and the current settings.
        void RefreshStrings();

    private:
        // One row of the sensor list, with the parts that change every second.
        struct SensorRow
        {
            std::string id;
            winrt::Microsoft::UI::Xaml::FrameworkElement valueLine{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::TextBlock receivedText{ nullptr };
        };

        // Poll every second: the connection state, the sensor values and the list when its structure changes.
        void startPolling();
        void onPoll();
        void syncServerState(const telaviva::Snapshot& snapshot);
        void updateTokenPlaceholder(const telaviva::SensorServerSettings& server);
        // Shows what the store holds for the address: the placeholder for a saved token, and the warning for an unreadable one.
        void showTokenStatus(telaviva::SensorTokenStatus status);
        void buildSensorRows(const telaviva::Snapshot& snapshot);
        void updateSensorRows(const telaviva::Snapshot& snapshot);

        // Reads the server fields and checks them. The address is normalized by the core; a refused one is put back
        // with its reason. False when a field is not valid.
        std::optional<telaviva::SensorServerSettings> readServerFields(const telaviva::SensorServerSettings& base);
        // Submits the server fields as the page shows them, in one settings update. False when a field is not valid.
        bool commitServer();
        void onTokenCommit();
        void onRemoveServer();

        void startTest();
        void onTestTick();
        void onTestResult(const telaviva::HaBrowseSnapshot& result);
        void finishTest(bool succeeded, std::string_view errorKey);
        void stopTest();
        // While a test runs, a spinner stands in for the status dot of the test line, as on the About page.
        void setTestBusy(bool busy);

        void showNotice(std::string_view key);
        void clearNotice();
        void submitSensors(const telaviva::SensorSettings& sensors);
        void onRename(const std::string& id);
        void onRemove(const std::string& id);
        void onAddSensor();

        telaviva::host::ISettingsHost* host_ = nullptr;
        // Set false when the page is destroyed, so a result that arrives late does nothing.
        std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
        // Revision the controls were built from; 0 until the first snapshot has arrived.
        std::uint64_t builtRevision_ = 0;
        // True while the controls are rebuilt, so the focus change of the rebuild commits nothing.
        bool rebuilding_ = false;
        // Set while a control is changed in code, so the change is not sent back.
        bool suppress_ = false;
        // The sensor list the rows were built for, and the address the token placeholder reflects.
        std::string rowsSignature_;
        std::string tokenKey_;
        std::vector<SensorRow> sensorRows_;

        // The connection test: running, the 500 ms ticks so far, and the timer that drives them.
        bool testing_ = false;
        int testTicks_ = 0;
        winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer testTimer_{ nullptr };
        winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer poll_{ nullptr };

        winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch enabledSwitch_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::InfoBar noticeBar_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::TextBox addressBox_{ nullptr };
        // Warning under the address while it starts with http://, so the token would cross the network unencrypted.
        winrt::Microsoft::UI::Xaml::Controls::InfoBar insecureBar_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::PasswordBox tokenBox_{ nullptr };
        // Warning under the token box while the saved token cannot be read.
        winrt::Microsoft::UI::Xaml::FrameworkElement tokenLine_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::Button testButton_{ nullptr };
        winrt::Microsoft::UI::Xaml::FrameworkElement testLine_{ nullptr };
        // The spinner inside the test line, shown only while the test runs.
        winrt::Microsoft::UI::Xaml::Controls::ProgressRing testRing_{ nullptr };
        winrt::Microsoft::UI::Xaml::FrameworkElement stateLine_{ nullptr };
        winrt::Microsoft::UI::Xaml::FrameworkElement errorLine_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::Button removeServerButton_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::Button addSensorButton_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::StackPanel sensorsPanel_{ nullptr };
    };
}

namespace winrt::TelaViva::factory_implementation
{
    struct SensorsPage : SensorsPageT<SensorsPage, implementation::SensorsPage>
    {
    };
}
