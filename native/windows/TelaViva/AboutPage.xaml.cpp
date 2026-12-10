// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "AboutPage.xaml.h"
#include "ThirdPartyNoticesDialog.xaml.h"
#include "Host/LineIcon.h"
#include "Host/SettingRow.h"
#include "Host/Strings.h"

#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Globalization.DateTimeFormatting.h>
#include <winrt/Windows.System.h>

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <optional>
#include <string>
#include <string_view>

#if __has_include("AboutPage.g.cpp")
#include "AboutPage.g.cpp"
#endif

namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;
namespace xc = winrt::Microsoft::UI::Xaml::Controls;

constexpr wchar_t kProductName[] = L"TelaViva OLED";
constexpr wchar_t kProjectUrl[] = L"https://github.com/ksfreitas/telaviva-oled";

std::wstring wstr(std::string_view key)
{
    return telaviva::host::Str(key);
}

winrt::hstring loc(std::string_view key)
{
    return winrt::hstring{ telaviva::host::Str(key) };
}

std::wstring utf8ToWide(const std::string& value)
{
    if (value.empty()) {
        return {};
    }
    const int size = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (size <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), out.data(), size);
    return out;
}

// Replaces the first placeholder in text, such as {0}. Text without the placeholder is returned unchanged.
std::wstring fillPlaceholder(std::wstring text, const std::wstring& placeholder, const std::wstring& value)
{
    const std::size_t at = text.find(placeholder);
    if (at != std::wstring::npos) {
        text.replace(at, placeholder.size(), value);
    }
    return text;
}

// Application resources resolve theme keys for the active theme, so the page follows
// light, dark and high contrast without a palette of its own.
xaml::Style themeStyle(std::wstring_view key)
{
    return xaml::Application::Current().Resources().Lookup(winrt::box_value(winrt::hstring{ key })).as<xaml::Style>();
}

// The project address without its scheme, as the macOS About page shows it.
winrt::hstring projectDisplay()
{
    constexpr std::wstring_view kScheme = L"https://";
    return winrt::hstring{ std::wstring(kProjectUrl).substr(kScheme.size()) };
}

// Formats a Unix time in seconds with the Windows short date and short time.
// winrt::clock::from_time_t converts the Unix time to the DateTime time point.
std::wstring formatUnixTime(std::int64_t unixSeconds)
{
    const winrt::Windows::Globalization::DateTimeFormatting::DateTimeFormatter formatter{ L"shortdate shorttime" };
    const winrt::hstring text = formatter.Format(winrt::clock::from_time_t(static_cast<std::time_t>(unixSeconds)));
    return std::wstring(text.c_str(), text.size());
}

// MakeSettingRow puts the header and the description in a stack of two TextBlocks inside the card's
// grid. They are read back here, so the status row can change its text without being rebuilt, since a
// rebuild would move the buttons and drop keyboard focus.
void findRowText(xaml::FrameworkElement const& row, xc::TextBlock& title, xc::TextBlock& description)
{
    xc::Grid grid{ nullptr };
    if (auto card = row.try_as<xc::Border>()) {
        grid = card.Child().try_as<xc::Grid>();
    }
    if (!grid) {
        return;
    }
    for (auto const& child : grid.Children()) {
        auto labels = child.try_as<xc::StackPanel>();
        if (!labels || labels.Children().Size() != 2) {
            continue;
        }
        auto first = labels.Children().GetAt(0).try_as<xc::TextBlock>();
        auto second = labels.Children().GetAt(1).try_as<xc::TextBlock>();
        if (first && second) {
            title = first;
            description = second;
            return;
        }
    }
}

}  // namespace

namespace winrt::TelaViva::implementation
{
    AboutPage::AboutPage()
    {
        InitializeComponent();
        ProductName().Text(winrt::hstring{ kProductName });

        // The 40 px app mark is drawn from vector shapes in code, so it needs no image file beside the executable.
        AppMarkHost().Child(telaviva::host::MakeAppMark(40));

        Loaded([this](auto const&, auto const&) { startChecking(); });
        Unloaded([this](auto const&, auto const&) { stopChecking(); });
        RefreshStrings();
    }

    AboutPage::~AboutPage()
    {
        if (alive_) {
            *alive_ = false;
        }
    }

    void AboutPage::SetHost(telaviva::host::ISettingsHost* host)
    {
        host_ = host;
        RefreshStrings();
    }

    void AboutPage::RefreshStrings()
    {
        PageTitle().Text(loc("settings.tab.about"));
        setVersionText();
        CopyrightText().Text(loc("about.copyright"));

        // Rebuilt rather than edited in place, so the labels follow the language.
        RowsPanel().Children().Clear();

        // Note under the identity card. The button opens a page of Windows Settings, which is local, so no network is used.
        xaml::FrameworkElement trayHint = telaviva::host::MakeNoteBar(
            loc("about.trayHint.title"), loc("about.trayHint.body"), loc("about.trayHint.open"), []() {
                static_cast<void>(winrt::Windows::System::Launcher::LaunchUriAsync(
                    winrt::Windows::Foundation::Uri{ L"ms-settings:taskbar" }));
            });
        trayHint.Margin(xaml::Thickness{ 0, 4, 0, 0 });
        RowsPanel().Children().Append(trayHint);

        // Updates. The automatic check switch is the first row, as on macOS.
        RowsPanel().Children().Append(telaviva::host::MakeSectionHeader(loc("about.update.title"), false));

        // The switch shows the saved preference. It is set before the handler is attached, so
        // showing the preference does not call back into the host.
        xc::ToggleSwitch autoSwitch;
        autoSwitch.OnContent(winrt::box_value(winrt::hstring{}));
        autoSwitch.OffContent(winrt::box_value(winrt::hstring{}));
        autoSwitch.IsOn(host_ ? host_->autoUpdateCheckEnabled() : false);
        xaml::Automation::AutomationProperties::SetName(autoSwitch, loc("about.update.auto"));
        autoSwitch.Toggled([this](auto const& sender, auto const&) {
            // The revert below raises Toggled again; while it runs, this handler does nothing.
            if (suppressAutoToggle_ || !host_) {
                return;
            }
            const xc::ToggleSwitch toggle = sender.as<xc::ToggleSwitch>();
            const bool wanted = toggle.IsOn();
            // false means the preference could not be stored, so the switch shows the saved (previous) state again.
            if (!host_->setAutoUpdateCheckEnabled(wanted)) {
                suppressAutoToggle_ = true;
                toggle.IsOn(!wanted);
                suppressAutoToggle_ = false;
            }
        });
        RowsPanel().Children().Append(telaviva::host::MakeSettingRow(
            L"update", loc("about.update.auto"), loc("about.update.autoHelp"), autoSwitch));

        RowsPanel().Children().Append(buildUpdateRow());

        // Project. The site opens in the browser.
        RowsPanel().Children().Append(telaviva::host::MakeSectionHeader(loc("about.project.title"), false));

        xc::Button site;
        site.Content(winrt::box_value(loc("about.site.open")));
        xaml::Automation::AutomationProperties::SetName(site, loc("about.site.title"));
        site.Click([](auto const&, auto const&) {
            static_cast<void>(winrt::Windows::System::Launcher::LaunchUriAsync(
                winrt::Windows::Foundation::Uri{ kProjectUrl }));
        });
        RowsPanel().Children().Append(telaviva::host::MakeSettingRow(
            L"link", loc("about.site.title"), projectDisplay(), site));

        // Licenses. The notices open in a dialog inside the app.
        RowsPanel().Children().Append(telaviva::host::MakeSectionHeader(loc("about.licenses.title"), false));

        xaml::FrameworkElement licenses = telaviva::host::MakeChevronRow(
            L"code", loc("about.thirdParty.title"), loc("about.thirdParty.detail"), [this]() {
                auto dialog = winrt::make<winrt::TelaViva::implementation::ThirdPartyNoticesDialog>();
                dialog.XamlRoot(XamlRoot());
                dialog.ShowAsync();
            });
        // The chevron row uses its description as help text; the page's hint is the help text instead.
        if (auto card = licenses.try_as<xc::Border>()) {
            if (auto button = card.Child().try_as<xc::Button>()) {
                xaml::Automation::AutomationProperties::SetHelpText(button, loc("about.thirdParty.hint"));
            }
        }
        RowsPanel().Children().Append(licenses);

        refreshUpdate();
    }

    xaml::FrameworkElement AboutPage::buildUpdateRow()
    {
        // The rows are rebuilt, so the open button of the previous build is gone with them.
        openButton_ = nullptr;

        // The ring shows while a check runs, next to the buttons. refreshUpdate sets its visibility.
        statusRing_ = xc::ProgressRing();
        statusRing_.Width(16);
        statusRing_.Height(16);
        statusRing_.VerticalAlignment(xaml::VerticalAlignment::Center);
        statusRing_.Visibility(xaml::Visibility::Collapsed);

        // Check now is kept for the life of the built page, so it keeps its place while the check runs.
        checkButton_ = xc::Button();
        checkButton_.Content(winrt::box_value(loc("about.update.checkNow")));
        checkButton_.Click([this](auto const&, auto const&) {
            if (host_) {
                host_->updateChecker().checkNow();
            }
        });
        xaml::Automation::AutomationProperties::SetName(checkButton_, loc("about.update.checkNow"));

        // The buttons are the row's control. Open release is appended to this panel by refreshUpdate.
        actionsPanel_ = xc::StackPanel();
        actionsPanel_.Orientation(xc::Orientation::Horizontal);
        actionsPanel_.Spacing(8);
        actionsPanel_.Children().Append(statusRing_);
        actionsPanel_.Children().Append(checkButton_);

        // The title starts with the checking text and the description is empty; refreshUpdate sets both.
        statusRow_ = telaviva::host::MakeSettingRow(
            L"update", loc("about.update.checking"), winrt::hstring{}, actionsPanel_);
        findRowText(statusRow_, statusTitle_, statusDescription_);
        return statusRow_;
    }

    void AboutPage::startChecking()
    {
        if (!host_) {
            return;
        }
        alive_ = std::make_shared<bool>(true);
        auto dispatcher = DispatcherQueue();
        // Called from the checker's worker thread: the UI work is queued and skipped once the page stops.
        host_->updateChecker().setOnChanged([alive = alive_, dispatcher, this]() {
            static_cast<void>(dispatcher.TryEnqueue([alive, this]() {
                if (*alive) {
                    refreshUpdate();
                }
            }));
        });
        host_->updateChecker().checkIfNeeded();
        refreshUpdate();
    }

    void AboutPage::stopChecking()
    {
        if (alive_) {
            *alive_ = false;
        }
        if (host_) {
            host_->updateChecker().setOnChanged({});
        }
    }

    void AboutPage::refreshUpdate()
    {
        if (!statusTitle_) {
            return;
        }
        const telaviva::UpdateState state = host_ ? host_->updateChecker().state() : telaviva::UpdateState{};

        const bool checking = state.kind == telaviva::UpdateKind::Idle || state.kind == telaviva::UpdateKind::Checking;
        statusRing_.IsActive(checking);
        statusRing_.Visibility(checking ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
        checkButton_.IsEnabled(state.kind != telaviva::UpdateKind::Checking);

        std::wstring label;
        switch (state.kind) {
        case telaviva::UpdateKind::Idle:
        case telaviva::UpdateKind::Checking:
            label = wstr("about.update.checking");
            break;
        case telaviva::UpdateKind::UpToDate:
            label = wstr("about.update.upToDate");
            break;
        case telaviva::UpdateKind::UpdateAvailable:
            label = fillPlaceholder(wstr("about.update.available"), L"{version}", utf8ToWide(state.remoteVersion));
            break;
        case telaviva::UpdateKind::NoRelease:
            label = wstr("about.update.noRelease");
            break;
        case telaviva::UpdateKind::RateLimited:
            label = wstr("about.update.rateLimited");
            break;
        case telaviva::UpdateKind::Failed:
            label = wstr("about.update.failed");
            break;
        }

        // The status text is the row title; the row's automation name follows it.
        statusTitle_.Text(winrt::hstring{ label });
        xaml::Automation::AutomationProperties::SetName(statusRow_, winrt::hstring{ label });

        // The last checked line appears once a check has settled, and stays hidden before that.
        std::optional<std::int64_t> settled;
        if (host_) {
            settled = host_->updateChecker().lastSettledUnixSeconds();
        }
        if (settled) {
            statusDescription_.Text(winrt::hstring{
                fillPlaceholder(wstr("about.update.lastChecked"), L"{0}", formatUnixTime(*settled)) });
            statusDescription_.Visibility(xaml::Visibility::Visible);
        } else {
            statusDescription_.Visibility(xaml::Visibility::Collapsed);
        }

        // The open button is added and removed here, so the Check now button keeps its place.
        if (state.kind == telaviva::UpdateKind::UpdateAvailable) {
            if (!openButton_) {
                openButton_ = xc::Button();
                openButton_.Style(themeStyle(L"AccentButtonStyle"));
                openButton_.Content(winrt::box_value(loc("about.update.openRelease")));
                openButton_.Click([this](auto const&, auto const&) {
                    if (!host_) {
                        return;
                    }
                    const std::string url = host_->updateChecker().state().releaseUrl;
                    if (!url.empty()) {
                        static_cast<void>(winrt::Windows::System::Launcher::LaunchUriAsync(
                            winrt::Windows::Foundation::Uri{ utf8ToWide(url) }));
                    }
                });
                xaml::Automation::AutomationProperties::SetName(openButton_, loc("about.update.openRelease"));
                actionsPanel_.Children().Append(openButton_);
            }
        } else if (openButton_) {
            uint32_t index = 0;
            if (actionsPanel_.Children().IndexOf(openButton_, index)) {
                actionsPanel_.Children().RemoveAt(index);
            }
            openButton_ = nullptr;
        }
    }

    void AboutPage::setVersionText()
    {
        const std::wstring version = host_ ? utf8ToWide(host_->appVersion()) : std::wstring{};
        VersionText().Text(winrt::hstring{ fillPlaceholder(wstr("about.versionLicense"), L"{0}", version) });
    }
}
