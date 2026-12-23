// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#pragma once
#include "AdvancedPage.g.h"
#include "pch.h"
#include "Host/SettingsHost.h"
#include "Platform/CameraSelection.h"
#include "Platform/DeviceSelection.h"
#include "Platform/SettingsModel.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace winrt::TelaViva::implementation
{
    struct AdvancedPage : AdvancedPageT<AdvancedPage>
    {
        AdvancedPage();

        // Implementation-only: not part of the IDL, reached through get_self.
        void SetHost(telaviva::host::ISettingsHost* host);
        // Rebuilds the rows from Str() and refills the camera and device lists from the stored choices.
        void RefreshStrings();

    private:
        // Applies one change to a fresh draft of the current settings and submits the full payload.
        void edit(const std::function<void(telaviva::SettingsDraft&)>& change);
        // Refills the device picker and selects the stored choice. Runs on show, host set and language change, not on the poll.
        void fillDeviceBox();
        // Sets the camera switch from the stored setting without submitting the change.
        void syncAlwaysOn();
        // Sets the minimum face confidence slider from the stored setting without submitting the change.
        void syncFaceConfidence();
        // Starts the one-second poll that keeps the camera status, the infrared row, the in-use line and the notice current.
        void startPolling();
        // One poll tick: reads the snapshot once and passes it to every step below.
        void onPoll();
        // Enumerates cameras on the thread pool; the poll reads the cached list.
        void reloadCameras();
        void syncCameras(const std::optional<std::string>& selected);
        void fillCameraBox(const std::optional<std::string>& selected);
        void updateCameraStatus(const telaviva::Snapshot& snapshot);
        // Shows or hides the infrared switch row and sets the infrared status line from the snapshot.
        void updateInfrared(const telaviva::Snapshot& snapshot);
        // Sets the face confidence reading, the device in use and the notice from the snapshot and the device report.
        void updateReport(const telaviva::Snapshot& snapshot);

        telaviva::host::ISettingsHost* host_ = nullptr;
        // Set while the picker is written in code, so the write is not submitted.
        bool suppress_ = false;
        // Revision the rows were built from; 0 until the first snapshot has arrived.
        std::uint64_t builtRevision_ = 0;
        // Id of each picker item in item order. A stored id missing from the device list is the last item.
        std::vector<std::string> deviceIds_;
        // Selectable cameras in the picker, in the same order as its items after the default.
        std::vector<telaviva::CameraInfo> cameras_;

        winrt::Microsoft::UI::Xaml::Controls::ComboBox cameraBox_{ nullptr };
        // Camera status line, a status line built by MakeStatusLine and updated in place by the poll.
        winrt::Microsoft::UI::Xaml::FrameworkElement cameraStatus_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::InfoBar cameraInfoBar_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::HyperlinkButton cameraLink_{ nullptr };
        // Infrared switch row under the camera picker, shown only while the camera has an infrared source, and its status line.
        winrt::Microsoft::UI::Xaml::FrameworkElement infraredRow_{ nullptr };
        winrt::Microsoft::UI::Xaml::FrameworkElement infraredStatus_{ nullptr };

        winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch alwaysOnSwitch_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::Slider faceConfidenceSlider_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::Button faceConfidenceDefault_{ nullptr };
        // Shows the last check's reading; updateReport sets its text.
        winrt::Microsoft::UI::Xaml::Controls::TextBlock faceConfidenceReading_{ nullptr };
        // Whole percent last submitted or synced, so the slider's echo of a synced value is not submitted again. -1 before the first sync.
        int faceConfidenceSynced_ = -1;
        winrt::Microsoft::UI::Xaml::Controls::ComboBox deviceBox_{ nullptr };
        // The device-in-use status line, built by MakeStatusLine and updated by the poll.
        winrt::Microsoft::UI::Xaml::FrameworkElement inUseLine_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::InfoBar noticeBar_{ nullptr };
        winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer poll_{ nullptr };
    };
}

namespace winrt::TelaViva::factory_implementation
{
    struct AdvancedPage : AdvancedPageT<AdvancedPage, implementation::AdvancedPage>
    {
    };
}
