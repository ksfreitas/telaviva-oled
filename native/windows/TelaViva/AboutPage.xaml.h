// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#pragma once
#include "AboutPage.g.h"
#include "pch.h"
#include "Host/SettingsHost.h"

#include <memory>

namespace winrt::TelaViva::implementation
{
    struct AboutPage : AboutPageT<AboutPage>
    {
        AboutPage();
        ~AboutPage();

        // Implementation-only: not part of the IDL, reached through get_self.
        void SetHost(telaviva::host::ISettingsHost* host);
        // Rebuilds the rows from Str() and refreshes the version and the update state.
        void RefreshStrings();

    private:
        // Builds the Updates status row; its title, description and buttons are kept as members for refreshUpdate.
        winrt::Microsoft::UI::Xaml::FrameworkElement buildUpdateRow();
        // Starts the check when the page appears, and subscribes to the checker's changes.
        void startChecking();
        // Ends the subscription when the page goes away. The alive flag stops late callbacks.
        void stopChecking();
        // Shows the checker state in the row title, the last checked description, the ring and the buttons. UI thread only.
        void refreshUpdate();
        void setVersionText();

        telaviva::host::ISettingsHost* host_ = nullptr;
        // Set false before the subscription ends, so a queued refresh does nothing.
        std::shared_ptr<bool> alive_;
        // Set while the automatic check switch is reverted in code, so the revert does not call the host again.
        bool suppressAutoToggle_ = false;

        // Title (status text) and description (last checked line) of the status row, read back from MakeSettingRow.
        winrt::Microsoft::UI::Xaml::Controls::TextBlock statusTitle_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::TextBlock statusDescription_{ nullptr };
        // The status row card. Its automation name follows the status text.
        winrt::Microsoft::UI::Xaml::FrameworkElement statusRow_{ nullptr };
        // Shown in the buttons' panel while a check runs; collapsed it takes no room.
        winrt::Microsoft::UI::Xaml::Controls::ProgressRing statusRing_{ nullptr };
        // The row's control: the ring, Check now and, while an update is available, Open release.
        winrt::Microsoft::UI::Xaml::Controls::StackPanel actionsPanel_{ nullptr };
        winrt::Microsoft::UI::Xaml::Controls::Button checkButton_{ nullptr };
        // Present only while an update is available.
        winrt::Microsoft::UI::Xaml::Controls::Button openButton_{ nullptr };
    };
}

namespace winrt::TelaViva::factory_implementation
{
    struct AboutPage : AboutPageT<AboutPage, implementation::AboutPage>
    {
    };
}
