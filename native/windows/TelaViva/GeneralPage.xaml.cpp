// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "GeneralPage.xaml.h"
#include "Host/SettingRow.h"
#include "Host/SettingsPageSupport.h"
#include "Host/Strings.h"
#include "Platform/SettingsModel.h"

#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <string>
#include <utility>

#if __has_include("GeneralPage.g.cpp")
#include "GeneralPage.g.cpp"
#endif

namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;
namespace xc = winrt::Microsoft::UI::Xaml::Controls;

using telaviva::host::indexOfLocale;
using telaviva::host::kLocaleCount;
using telaviva::host::kLocales;
using telaviva::host::loc;
using telaviva::host::makeSwitch;

}  // namespace

namespace winrt::TelaViva::implementation
{
    GeneralPage::GeneralPage()
    {
        InitializeComponent();
        // The host arrives after construction, so the settings load when the page is first shown.
        Loaded([this](auto const&, auto const&) {
            tryLoad();
            // Programmatic focus on the first control, so arriving from the navigation pane lands in the page.
            if (languageBox_) {
                static_cast<void>(languageBox_.Focus(xaml::FocusState::Programmatic));
            }
        });
        RefreshStrings();
    }

    void GeneralPage::SetHost(telaviva::host::ISettingsHost* host)
    {
        host_ = host;
        tryLoad();
    }

    void GeneralPage::SetOnLanguageChanged(std::function<void()> callback)
    {
        onLanguageChanged_ = std::move(callback);
    }

    void GeneralPage::tryLoad()
    {
        // Loads once: later changes made elsewhere are not picked up, as on macOS.
        if (loaded_ || !host_ || !IsLoaded()) {
            return;
        }
        loaded_ = true;
        localeIndex_ = indexOfLocale(host_->currentSettings().locale);
        launchAtLogin_ = host_->launchAtLoginEnabled();
        RefreshStrings();
    }

    void GeneralPage::RefreshStrings()
    {
        PageTitle().Text(loc("settings.tab.general"));

        // Rebuilt rather than edited in place: the row helper does not expose its header text.
        // The selections live in members, so a rebuild keeps them.
        RowsPanel().Children().Clear();

        // General: language and launch at login. The first section has no top gap.
        RowsPanel().Children().Append(telaviva::host::MakeSectionHeader(loc("general"), true));

        const winrt::hstring languageHeader = loc("language");
        xc::ComboBox languageBox;
        languageBox.Items().Append(winrt::box_value(loc("systemLanguage")));
        languageBox.Items().Append(winrt::box_value(loc("english")));
        languageBox.Items().Append(winrt::box_value(loc("portuguese")));
        // The selection is set before the handler is attached, so building the picker raises no change.
        languageBox.SelectedIndex(localeIndex_);
        xaml::Automation::AutomationProperties::SetName(languageBox, languageHeader);
        languageBox_ = languageBox;
        languageBox.SelectionChanged([this](auto const& sender, auto const&) {
            const int index = sender.as<xc::ComboBox>().SelectedIndex();
            if (index < 0 || index >= kLocaleCount || index == localeIndex_) {
                return;
            }
            localeIndex_ = index;
            const std::string locale = kLocales[index];
            if (host_) {
                auto draft = telaviva::draftFromSnapshotSettings(host_->currentSettings());
                draft.locale = locale;
                host_->submit(telaviva::buildSettingsPayload(draft));
            }
            telaviva::host::setLanguage(locale);
            notifyLanguageChanged();
        });
        RowsPanel().Children().Append(telaviva::host::MakeSettingRow(L"globe", languageHeader, winrt::hstring{}, languageBox));

        const winrt::hstring launchHeader = loc("launch");
        xc::ToggleSwitch launchSwitch = makeSwitch(launchAtLogin_, launchHeader);
        launchSwitch.Toggled([this](auto const& sender, auto const&) {
            if (suppressToggle_ || !host_) {
                return;
            }
            const auto toggle = sender.as<xc::ToggleSwitch>();
            const bool enable = toggle.IsOn();
            const auto result = host_->setLaunchAtLogin(enable);
            if (result.ok) {
                launchAtLogin_ = enable;
                auto draft = telaviva::draftFromSnapshotSettings(host_->currentSettings());
                draft.launchAtLogin = enable;
                host_->submit(telaviva::buildSettingsPayload(draft));
                return;
            }

            // Reverts to the verified state. The guard keeps the revert from running this handler again.
            launchAtLogin_ = result.enabled;
            suppressToggle_ = true;
            toggle.IsOn(result.enabled);
            suppressToggle_ = false;

            xc::ContentDialog dialog;
            dialog.Title(winrt::box_value(loc("loginItemFailureTitle")));
            dialog.Content(winrt::box_value(winrt::hstring{ telaviva::host::Str("loginItemFailure") + L" " + result.error }));
            dialog.CloseButtonText(loc("ok"));
            dialog.XamlRoot(XamlRoot());
            dialog.ShowAsync();
        });
        RowsPanel().Children().Append(telaviva::host::MakeSettingRow(L"rocket", launchHeader, loc("launchHelp"), launchSwitch));
    }

    void GeneralPage::notifyLanguageChanged()
    {
        if (!onLanguageChanged_) {
            return;
        }
        // Deferred past the picker's change handler: the callback rebuilds this page, including the picker raising it.
        DispatcherQueue().TryEnqueue([callback = onLanguageChanged_] { callback(); });
    }
}
