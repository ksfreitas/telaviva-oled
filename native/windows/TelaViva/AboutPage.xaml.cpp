// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "AboutPage.xaml.h"
#include "ThirdPartyNoticesDialog.xaml.h"
#include "Host/SettingRow.h"
#include "Host/Strings.h"

#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Globalization.DateTimeFormatting.h>
#include <winrt/Windows.System.h>

#include <cstddef>
#include <cstdint>
#include <ctime>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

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

// Application resources resolve theme keys for the active theme, so the page follows
// light, dark and high contrast without a palette of its own.
xaml::Media::Brush themeBrush(std::wstring_view key)
{
    return xaml::Application::Current().Resources().Lookup(winrt::box_value(winrt::hstring{ key })).as<xaml::Media::Brush>();
}

xaml::Style themeStyle(std::wstring_view key)
{
    return xaml::Application::Current().Resources().Lookup(winrt::box_value(winrt::hstring{ key })).as<xaml::Style>();
}

// file:/// URI of Assets\AppIcon256.png beside the executable, with backslashes turned into slashes
// and spaces escaped, so the folder may sit anywhere.
std::wstring appIconUri()
{
    std::vector<wchar_t> buffer(32768);
    const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
    const std::wstring path(buffer.data(), length);
    const std::wstring folder = path.substr(0, path.find_last_of(L'\\'));

    std::wstring uri = L"file:///";
    for (const wchar_t c : folder + L"\\Assets\\AppIcon256.png") {
        if (c == L'\\') {
            uri += L'/';
        } else if (c == L' ') {
            uri += L"%20";
        } else {
            uri += c;
        }
    }
    return uri;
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

}  // namespace

namespace winrt::TelaViva::implementation
{
    AboutPage::AboutPage()
    {
        InitializeComponent();
        ProductName().Text(winrt::hstring{ kProductName });

        // The icon is optional: if it cannot be loaded, the image collapses and the page still works.
        xc::Image icon = AppIconImage();
        try {
            xaml::Media::Imaging::BitmapImage bitmap;
            bitmap.UriSource(winrt::Windows::Foundation::Uri{ appIconUri() });
            bitmap.ImageFailed([icon](auto const&, auto const&) { icon.Visibility(xaml::Visibility::Collapsed); });
            icon.Source(bitmap);
        } catch (winrt::hresult_error const&) {
            icon.Visibility(xaml::Visibility::Collapsed);
        }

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

        // Updates. The automatic check switch is the first row, as on macOS.
        RowsPanel().Children().Append(telaviva::host::MakeSectionHeader(loc("about.update.title")));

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
            loc("about.update.auto"), loc("about.update.autoHelp"), autoSwitch));

        RowsPanel().Children().Append(buildUpdateCard());

        // About. The notices open in a dialog inside the app, and the site opens in the browser.
        RowsPanel().Children().Append(telaviva::host::MakeSectionHeader(loc("about.section.title")));

        xc::Button licenses;
        licenses.Content(winrt::box_value(loc("about.thirdParty.licenses")));
        xaml::Automation::AutomationProperties::SetName(licenses, loc("about.thirdParty.title"));
        xaml::Automation::AutomationProperties::SetHelpText(licenses, loc("about.thirdParty.hint"));
        licenses.Click([this](auto const&, auto const&) {
            auto dialog = winrt::make<winrt::TelaViva::implementation::ThirdPartyNoticesDialog>();
            dialog.XamlRoot(XamlRoot());
            dialog.ShowAsync();
        });
        RowsPanel().Children().Append(telaviva::host::MakeSettingRow(
            loc("about.thirdParty.title"), loc("about.thirdParty.detail"), licenses));

        xc::Button site;
        site.Content(winrt::box_value(loc("about.site.open")));
        xaml::Automation::AutomationProperties::SetName(site, loc("about.site.title"));
        site.Click([](auto const&, auto const&) {
            static_cast<void>(winrt::Windows::System::Launcher::LaunchUriAsync(
                winrt::Windows::Foundation::Uri{ kProjectUrl }));
        });
        RowsPanel().Children().Append(telaviva::host::MakeSettingRow(
            loc("about.site.title"), projectDisplay(), site));

        refreshUpdate();
    }

    xaml::FrameworkElement AboutPage::buildUpdateCard()
    {
        // The rows are rebuilt, so the open button of the previous build is gone with them.
        openButton_ = nullptr;

        // The status line is a dot and text. refreshUpdate updates it in place.
        statusLine_ = telaviva::host::MakeStatusLine(telaviva::host::StatusKind::Neutral, loc("about.update.checking"));

        // While a check runs, a ring and the checking text show instead of the status line. There is no dot.
        statusRing_ = xc::ProgressRing();
        statusRing_.IsActive(true);
        statusRing_.Width(16);
        statusRing_.Height(16);
        statusRing_.VerticalAlignment(xaml::VerticalAlignment::Center);

        checkingText_ = xc::TextBlock();
        checkingText_.Style(themeStyle(L"BodyTextBlockStyle"));
        checkingText_.TextWrapping(xaml::TextWrapping::Wrap);
        checkingText_.VerticalAlignment(xaml::VerticalAlignment::Center);

        checkingRow_ = xc::StackPanel();
        checkingRow_.Orientation(xc::Orientation::Horizontal);
        checkingRow_.Spacing(8);
        checkingRow_.Children().Append(statusRing_);
        checkingRow_.Children().Append(checkingText_);

        // The last checked line. Its text is set by refreshUpdate, and it stays collapsed until a check settles.
        lastCheckedText_ = xc::TextBlock();
        lastCheckedText_.Style(themeStyle(L"CaptionTextBlockStyle"));
        lastCheckedText_.Foreground(themeBrush(L"TextFillColorSecondaryBrush"));
        lastCheckedText_.TextWrapping(xaml::TextWrapping::Wrap);
        lastCheckedText_.Visibility(xaml::Visibility::Collapsed);

        xc::StackPanel statusArea;
        statusArea.Spacing(2);
        statusArea.Children().Append(statusLine_);
        statusArea.Children().Append(checkingRow_);
        statusArea.Children().Append(lastCheckedText_);

        // Check now is kept for the life of the card, so it keeps focus while the check runs.
        checkButton_ = xc::Button();
        checkButton_.Content(winrt::box_value(loc("about.update.checkNow")));
        checkButton_.Click([this](auto const&, auto const&) {
            if (host_) {
                host_->updateChecker().checkNow();
            }
        });
        xaml::Automation::AutomationProperties::SetName(checkButton_, loc("about.update.checkNow"));

        actionsPanel_ = xc::StackPanel();
        actionsPanel_.Orientation(xc::Orientation::Horizontal);
        actionsPanel_.Spacing(8);
        actionsPanel_.Children().Append(checkButton_);

        xc::StackPanel body;
        body.Spacing(12);
        body.Children().Append(statusArea);
        body.Children().Append(actionsPanel_);

        xc::Border card;
        card.Background(themeBrush(L"CardBackgroundFillColorDefaultBrush"));
        card.BorderBrush(themeBrush(L"CardStrokeColorDefaultBrush"));
        card.BorderThickness(xaml::Thickness{ 1, 1, 1, 1 });
        card.CornerRadius(xaml::CornerRadius{ 4, 4, 4, 4 });
        card.Padding(xaml::Thickness{ 16, 12, 16, 12 });
        card.Child(body);
        return card;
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
        if (!statusLine_) {
            return;
        }
        const telaviva::UpdateState state = host_ ? host_->updateChecker().state() : telaviva::UpdateState{};

        const bool checking = state.kind == telaviva::UpdateKind::Idle || state.kind == telaviva::UpdateKind::Checking;
        checkingRow_.Visibility(checking ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
        statusLine_.Visibility(checking ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);
        checkButton_.IsEnabled(state.kind != telaviva::UpdateKind::Checking);

        std::wstring label;
        telaviva::host::StatusKind kind = telaviva::host::StatusKind::Neutral;
        switch (state.kind) {
        case telaviva::UpdateKind::Idle:
        case telaviva::UpdateKind::Checking:
            label = wstr("about.update.checking");
            break;
        case telaviva::UpdateKind::UpToDate:
            kind = telaviva::host::StatusKind::Ok;
            label = wstr("about.update.upToDate");
            break;
        case telaviva::UpdateKind::UpdateAvailable: {
            kind = telaviva::host::StatusKind::Ok;
            label = wstr("about.update.available");
            const std::wstring placeholder = L"{version}";
            const std::size_t at = label.find(placeholder);
            if (at != std::wstring::npos) {
                label.replace(at, placeholder.size(), utf8ToWide(state.remoteVersion));
            }
            break;
        }
        case telaviva::UpdateKind::NoRelease:
            label = wstr("about.update.noRelease");
            break;
        case telaviva::UpdateKind::RateLimited:
            kind = telaviva::host::StatusKind::Warning;
            label = wstr("about.update.rateLimited");
            break;
        case telaviva::UpdateKind::Failed:
            kind = telaviva::host::StatusKind::Error;
            label = wstr("about.update.failed");
            break;
        }

        if (checking) {
            checkingText_.Text(winrt::hstring{ label });
            xaml::Automation::AutomationProperties::SetName(checkingText_, winrt::hstring{ label });
        } else {
            telaviva::host::UpdateStatusLine(statusLine_, kind, winrt::hstring{ label });
        }

        // The last checked line appears once a check has settled, and stays hidden before that.
        std::optional<std::int64_t> settled;
        if (host_) {
            settled = host_->updateChecker().lastSettledUnixSeconds();
        }
        if (settled) {
            std::wstring line = wstr("about.update.lastChecked");
            const std::wstring placeholder = L"{0}";
            const std::size_t at = line.find(placeholder);
            if (at != std::wstring::npos) {
                line.replace(at, placeholder.size(), formatUnixTime(*settled));
            }
            lastCheckedText_.Text(winrt::hstring{ line });
            lastCheckedText_.Visibility(xaml::Visibility::Visible);
        } else {
            lastCheckedText_.Visibility(xaml::Visibility::Collapsed);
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
        std::wstring line = wstr("about.version");
        if (host_) {
            line += L" " + utf8ToWide(host_->appVersion());
        }
        VersionText().Text(winrt::hstring{ line });
    }
}
