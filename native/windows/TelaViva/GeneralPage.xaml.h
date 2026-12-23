// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#pragma once
#include "GeneralPage.g.h"
#include "pch.h"
#include "Host/SettingsHost.h"

#include <functional>

namespace winrt::TelaViva::implementation
{
    struct GeneralPage : GeneralPageT<GeneralPage>
    {
        GeneralPage();

        // Implementation-only: not part of the IDL, reached through get_self.
        void SetHost(telaviva::host::ISettingsHost* host);
        // Rebuilds the rows from Str() and keeps the current selections.
        void RefreshStrings();
        // Called after the language changes; runs on the UI thread, after the change handler returns.
        void SetOnLanguageChanged(std::function<void()> callback);

    private:
        // Loads the settings once, when the host is set and the page is shown.
        void tryLoad();
        void notifyLanguageChanged();

        telaviva::host::ISettingsHost* host_ = nullptr;
        std::function<void()> onLanguageChanged_;
        // Index into the language picker: 0 auto, 1 en-US, 2 pt-BR.
        int localeIndex_ = 0;
        bool launchAtLogin_ = false;
        bool loaded_ = false;
        // Set while the toggle is reverted in code, so the revert does not re-run the handler.
        bool suppressToggle_ = false;

        winrt::Microsoft::UI::Xaml::Controls::ComboBox languageBox_{ nullptr };
    };
}

namespace winrt::TelaViva::factory_implementation
{
    struct GeneralPage : GeneralPageT<GeneralPage, implementation::GeneralPage>
    {
    };
}
