// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "GeneralPage.xaml.h"
#include "Host/SettingRow.h"
#include "Host/Strings.h"
#include "Platform/CameraSelection.h"
#include "Platform/CameraStatusText.h"
#include "Platform/MonitoredDisplayRules.h"
#include "Platform/ProtectionRules.h"
#include "Platform/SettingsModel.h"

#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.NumberFormatting.h>
#include <winrt/Windows.System.UserProfile.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.System.Threading.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cwctype>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if __has_include("GeneralPage.g.cpp")
#include "GeneralPage.g.cpp"
#endif

namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;
namespace xc = winrt::Microsoft::UI::Xaml::Controls;

// Picker order: system (auto), English (US), Portuguese (Brazil). The core takes these values.
constexpr const char* kLocales[] = { "auto", "en-US", "pt-BR" };
constexpr int kLocaleCount = 3;

// Mirrors the core limits in crates/telaviva-core/src/settings.rs validate().
constexpr double kPresenceIntervalMin = 5.0;
constexpr double kPresenceIntervalMax = 300.0;
constexpr double kReturnIntervalMin = 0.25;
constexpr double kReturnIntervalMax = 5.0;
constexpr double kMinBrightnessMin = 1.0;
constexpr double kMinBrightnessMax = 90.0;
// Lock delay range in seconds, as the settings draft clamps it.
constexpr double kLockDelayMin = 1.0;
constexpr double kLockDelayMax = 300.0;

// One second in 100 ns ticks, the unit of TimeSpan.
constexpr std::int64_t kOneSecondTicks = 10'000'000;
// Keep-awake status refresh interval, two seconds.
constexpr std::int64_t kTwoSecondsTicks = 2 * kOneSecondTicks;

int indexOfLocale(std::string_view locale)
{
    for (int i = 0; i < kLocaleCount; ++i) {
        if (locale == kLocales[i]) {
            return i;
        }
    }
    // Empty before the first snapshot, and any unknown value, shows the system choice.
    return 0;
}

winrt::hstring loc(std::string_view key)
{
    return winrt::hstring{ telaviva::host::Str(key) };
}

winrt::hstring utf8(std::string_view text)
{
    if (text.empty()) {
        return {};
    }
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return winrt::hstring{ out };
}

// Switch with empty On and Off text; the row header already names the setting.
xc::ToggleSwitch makeSwitch(bool on, winrt::hstring const& name)
{
    xc::ToggleSwitch toggle;
    toggle.OnContent(winrt::box_value(winrt::hstring{}));
    toggle.OffContent(winrt::box_value(winrt::hstring{}));
    toggle.IsOn(on);
    xaml::Automation::AutomationProperties::SetName(toggle, name);
    return toggle;
}

// Return interval with up to two decimals, so 1.25 shows as "1.25" (pt-BR "1,25"). Auto uses the user's regional
// settings; an explicit language passes its tag and region. A formatting failure never throws: the caller gets
// a plain formatter, or none when even that cannot be built.
winrt::Windows::Globalization::NumberFormatting::INumberFormatter2 intervalFormatter(int localeIndex)
{
    namespace nf = winrt::Windows::Globalization::NumberFormatting;
    nf::DecimalFormatter formatter;
    try {
        if (localeIndex > 0 && localeIndex < kLocaleCount) {
            const std::string tag = kLocales[localeIndex];
            // The region is the part after '-', uppercased ("pt-BR" gives "BR"); a tag without one uses the home region.
            winrt::hstring region;
            const auto dash = tag.find('-');
            if (dash != std::string::npos && dash + 1 < tag.size()) {
                std::string code = tag.substr(dash + 1);
                for (auto& c : code) {
                    c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
                }
                region = utf8(code);
            }
            else {
                region = winrt::Windows::System::UserProfile::GlobalizationPreferences::HomeGeographicRegion();
            }
            formatter = nf::DecimalFormatter{ winrt::single_threaded_vector<winrt::hstring>({ utf8(tag) }), region };
        }

        nf::IncrementNumberRounder rounder;
        rounder.Increment(0.01);
        rounder.RoundingAlgorithm(nf::RoundingAlgorithm::RoundHalfUp);
        formatter.FractionDigits(0);
        formatter.IsGrouped(false);
        formatter.NumberRounder(rounder);
        return formatter.as<nf::INumberFormatter2>();
    }
    catch (const winrt::hresult_error&) {
        // Keep the default formatter; the NumberBox still accepts and shows the value.
    }
    try {
        return nf::DecimalFormatter{}.as<nf::INumberFormatter2>();
    }
    catch (const winrt::hresult_error&) {
        return nullptr;
    }
}

// Identity of the connected monitors. A change rebuilds the monitor rows.
std::string monitorSignature(const telaviva::Snapshot& snapshot)
{
    std::string signature;
    for (const auto& monitor : snapshot.monitors) {
        signature += monitor.id;
        signature.push_back('\n');
        signature += monitor.name;
        signature.push_back('\n');
    }
    // The built-in row appears and disappears with the visibility rule, so a change rebuilds it too.
    signature += telaviva::builtinEntryVisible(snapshot.builtinProtection) ? "builtin:1\n" : "builtin:0\n";
    return signature;
}

// Identity of the monitored display picker's choices: the built-in visibility and each monitor's id, name and usability.
std::string monitoredPickerSignature(const telaviva::Snapshot& snapshot)
{
    std::string signature = telaviva::builtinEntryVisible(snapshot.builtinProtection) ? "builtin:1\n" : "builtin:0\n";
    for (const auto& monitor : snapshot.monitors) {
        signature += monitor.id;
        signature.push_back('\n');
        signature += monitor.name;
        signature.push_back('\n');
        signature.push_back(telaviva::isUsableMonitor(monitor) ? '1' : '0');
        signature.push_back('\n');
    }
    return signature;
}

// The presence threshold shown for a display: its own entry when it has one, else the global value.
double presenceThresholdFor(const telaviva::SettingsSnapshot& settings, const std::string& displayId)
{
    if (!displayId.empty()) {
        const auto found = settings.presence_min_brightness_by_display.find(displayId);
        if (found != settings.presence_min_brightness_by_display.end()) {
            return found->second;
        }
    }
    return settings.presence_min_brightness_percent;
}

// The picker label: Automatic, the built-in screen's name, or the monitor's name as its monitor row shows it.
winrt::hstring monitoredDisplayLabel(const telaviva::MonitoredDisplayItem& item, const std::vector<telaviva::MonitorSnapshot>& monitors)
{
    if (item.automatic) {
        return loc("monitoredDisplayAutomatic");
    }
    if (item.builtin) {
        return loc("builtin.name");
    }
    for (const auto& monitor : monitors) {
        if (monitor.id == item.id) {
            return utf8(monitor.name.empty() ? monitor.id : monitor.name);
        }
    }
    return utf8(item.id);
}

// Keep-awake state: active is positive; blocked by policy or unavailable warns; off, waiting and paused are neutral.
telaviva::host::StatusKind keepAwakeKind(const std::string& state)
{
    if (state == "active") {
        return telaviva::host::StatusKind::Ok;
    }
    if (state == "policy" || state == "unavailable") {
        return telaviva::host::StatusKind::Warning;
    }
    return telaviva::host::StatusKind::Neutral;
}

// The status dot kind the shared camera helper names, as the status line draws it.
telaviva::host::StatusKind hostStatusKind(telaviva::StatusKind kind)
{
    switch (kind) {
    case telaviva::StatusKind::Ok:
        return telaviva::host::StatusKind::Ok;
    case telaviva::StatusKind::Warning:
        return telaviva::host::StatusKind::Warning;
    case telaviva::StatusKind::Neutral:
        break;
    }
    return telaviva::host::StatusKind::Neutral;
}

// The picker's list: selectable cameras with no repeated id. Every path that fills the ComboBox uses it.
std::vector<telaviva::CameraInfo> pickerCameras(const std::vector<telaviva::CameraInfo>& all)
{
    return telaviva::dedupeCameras(telaviva::selectableCameras(all), {});
}

bool sameCameras(const std::vector<telaviva::CameraInfo>& a, const std::vector<telaviva::CameraInfo>& b)
{
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (a[i].id != b[i].id || a[i].name != b[i].name) {
            return false;
        }
    }
    return true;
}

}  // namespace

namespace winrt::TelaViva::implementation
{
    GeneralPage::GeneralPage()
    {
        InitializeComponent();
        // The host arrives after construction, so the settings load when the page is first shown.
        Loaded([this](auto const&, auto const&) {
            tryLoad();
            reloadCameras();
            startPolling();
            // Restarts the keep-awake refresh when the page is shown again with the switch on.
            setKeepAwakeTimerRunning(host_ && host_->currentSettings().keep_awake_with_presence);
            // Programmatic focus on the first control, so arriving from the navigation pane lands in the page.
            if (languageBox_) {
                static_cast<void>(languageBox_.Focus(xaml::FocusState::Programmatic));
            }
        });
        Unloaded([this](auto const&, auto const&) {
            if (poll_) {
                poll_.Stop();
            }
            setKeepAwakeTimerRunning(false);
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
        const telaviva::Snapshot snapshot = host_ ? host_->latestSnapshot() : telaviva::Snapshot{};
        const telaviva::SettingsSnapshot& settings = snapshot.settings;
        builtRevision_ = snapshot.revision;
        monitorSignature_.clear();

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

        // OLED protection. Camera problems sit at the top, where the presence controls start.
        RowsPanel().Children().Append(telaviva::host::MakeSectionHeader(loc("protection.title")));

        cameraLink_ = xc::HyperlinkButton{};
        cameraLink_.Content(winrt::box_value(loc("cameraPrivacyLink")));
        cameraLink_.Click([](auto const&, auto const&) {
            static_cast<void>(winrt::Windows::System::Launcher::LaunchUriAsync(
                winrt::Windows::Foundation::Uri{ L"ms-settings:privacy-webcam" }));
        });
        cameraInfoBar_ = xc::InfoBar{};
        cameraInfoBar_.Severity(xc::InfoBarSeverity::Warning);
        cameraInfoBar_.IsClosable(false);
        cameraInfoBar_.IsOpen(false);
        cameraInfoBar_.Content(cameraLink_);
        RowsPanel().Children().Append(cameraInfoBar_);

        const bool presenceOn = settings.presence_protection_enabled;
        const winrt::hstring presenceHeader = loc("presence");
        xc::ToggleSwitch presenceSwitch = makeSwitch(presenceOn, presenceHeader);
        presenceSwitch.Toggled([this](auto const& sender, auto const&) {
            const bool enabled = sender.as<xc::ToggleSwitch>().IsOn();
            if (thresholdBox_) {
                thresholdBox_.IsEnabled(enabled);
            }
            edit([enabled](telaviva::SettingsDraft& draft) { draft.presenceProtectionEnabled = enabled; });
        });
        RowsPanel().Children().Append(telaviva::host::MakeSettingRow(L"face", presenceHeader, loc("presenceHelp"), presenceSwitch));

        const winrt::hstring saverHeader = loc("saver");
        xc::ToggleSwitch saverSwitch = makeSwitch(settings.screensaver_protection_enabled, saverHeader);
        saverSwitch.Toggled([this](auto const& sender, auto const&) {
            const bool enabled = sender.as<xc::ToggleSwitch>().IsOn();
            edit([enabled](telaviva::SettingsDraft& draft) { draft.screensaverProtectionEnabled = enabled; });
        });
        RowsPanel().Children().Append(telaviva::host::MakeSettingRow(L"monitor-moon", saverHeader, loc("saverHelp"), saverSwitch));

        // Presence check: the threshold, the monitored display, and the camera timing.
        RowsPanel().Children().Append(telaviva::host::MakeSectionHeader(loc("presenceCheck.title")));

        // Brightness at or below which the camera stays off. Editable only while presence protection is on.
        // It edits the monitored display's own value, or the global value when no display resolves.
        thresholdTarget_ = telaviva::thresholdTargetId(snapshot.monitoredDisplay);
        auto threshold = telaviva::host::MakeNumberBox(kMinBrightnessMin, kMinBrightnessMax,
            presenceThresholdFor(settings, thresholdTarget_), 1.0, L"%");
        thresholdBox_ = threshold.box;
        thresholdBox_.LargeChange(10.0);
        thresholdBox_.IsEnabled(presenceOn);
        xaml::Automation::AutomationProperties::SetName(thresholdBox_, loc("presenceMinBrightness"));
        thresholdBox_.ValueChanged([this](xc::NumberBox const&, xc::NumberBoxValueChangedEventArgs const& args) {
            // suppress_ keeps the programmatic refresh for another display from being saved.
            if (suppress_) {
                return;
            }
            const double value = args.NewValue();
            if (std::isnan(value)) {
                return;
            }
            // Writes this display's entry; other entries are kept because the draft copies the whole map.
            const std::string target = thresholdTarget_;
            edit([value, target](telaviva::SettingsDraft& draft) {
                if (target.empty()) {
                    draft.presenceMinBrightnessPercent = value;
                } else {
                    draft.presenceMinBrightnessByDisplay[target] = value;
                }
            });
        });
        RowsPanel().Children().Append(telaviva::host::MakeSettingRow(L"sun", loc("presenceMinBrightness"),
            loc("presenceMinBrightnessHelp"), threshold.element));

        // Monitored display: the display whose brightness decides when the camera runs. Directly below the threshold.
        monitoredBox_ = xc::ComboBox{};
        xaml::Automation::AutomationProperties::SetName(monitoredBox_, loc("monitoredDisplay"));
        monitoredBox_.SelectionChanged([this](auto const& sender, auto const&) {
            if (suppress_ || !host_) {
                return;
            }
            const int index = sender.as<xc::ComboBox>().SelectedIndex();
            if (index < 0 || index >= static_cast<int>(monitoredItems_.size())) {
                return;
            }
            // Index 0 is Automatic, which clears the selection.
            host_->submit(telaviva::buildSelectMonitoredDisplayPayload(telaviva::monitoredDisplayIdForIndex(monitoredItems_, index)));
        });
        fillMonitoredBox(snapshot);
        RowsPanel().Children().Append(telaviva::host::MakeSettingRow(L"monitor", loc("monitoredDisplay"), loc("monitoredDisplayHelp"), monitoredBox_));

        const winrt::hstring batteryHeader = loc("battery");
        xc::ToggleSwitch batterySwitch = makeSwitch(settings.suspend_presence_on_battery, batteryHeader);
        batterySwitch.Toggled([this](auto const& sender, auto const&) {
            const bool enabled = sender.as<xc::ToggleSwitch>().IsOn();
            edit([enabled](telaviva::SettingsDraft& draft) { draft.suspendPresenceOnBattery = enabled; });
        });
        RowsPanel().Children().Append(telaviva::host::MakeSettingRow(L"battery", batteryHeader, loc("batteryHelp"), batterySwitch));

        auto checkInterval = telaviva::host::MakeNumberBox(kPresenceIntervalMin, kPresenceIntervalMax,
            settings.presence_sampling_interval_s, 1.0, L"s");
        checkInterval.box.LargeChange(10.0);
        xaml::Automation::AutomationProperties::SetName(checkInterval.box, loc("check"));
        checkInterval.box.ValueChanged([this](xc::NumberBox const&, xc::NumberBoxValueChangedEventArgs const& args) {
            const double value = args.NewValue();
            if (std::isnan(value)) {
                return;
            }
            edit([value](telaviva::SettingsDraft& draft) { draft.presenceSamplingIntervalS = value; });
        });
        RowsPanel().Children().Append(telaviva::host::MakeSettingRow(L"timer", loc("check"), loc("checkHelp"), checkInterval.element));

        auto returnInterval = telaviva::host::MakeNumberBox(kReturnIntervalMin, kReturnIntervalMax,
            settings.return_sampling_interval_s, 0.25, L"s");
        returnInterval.box.LargeChange(2.5);
        if (const auto formatter = intervalFormatter(localeIndex_)) {
            returnInterval.box.NumberFormatter(formatter);
        }
        xaml::Automation::AutomationProperties::SetName(returnInterval.box, loc("return"));
        returnInterval.box.ValueChanged([this](xc::NumberBox const&, xc::NumberBoxValueChangedEventArgs const& args) {
            const double value = args.NewValue();
            if (std::isnan(value)) {
                return;
            }
            edit([value](telaviva::SettingsDraft& draft) { draft.returnSamplingIntervalS = value; });
        });
        RowsPanel().Children().Append(telaviva::host::MakeSettingRow(L"eye", loc("return"), loc("returnHelp"), returnInterval.element));

        // Keep awake while a face is detected. Its status line sits inside the switch row and follows the host,
        // refreshed by a timer while on.
        RowsPanel().Children().Append(telaviva::host::MakeSectionHeader(loc("keepAwake.title")));
        const bool keepAwakeOn = settings.keep_awake_with_presence;
        keepAwakeStatus_ = telaviva::host::MakeStatusLine(telaviva::host::StatusKind::Neutral, winrt::hstring{}, true);
        const winrt::hstring keepAwakeHeader = loc("keepAwake.toggle");
        xc::ToggleSwitch keepAwakeSwitch = makeSwitch(keepAwakeOn, keepAwakeHeader);
        keepAwakeSwitch.Toggled([this](auto const& sender, auto const&) {
            const bool enabled = sender.as<xc::ToggleSwitch>().IsOn();
            edit([enabled](telaviva::SettingsDraft& draft) { draft.keepAwakeWithPresence = enabled; });
            // Shown at once, without waiting for the host; the timer takes over from the host state while on.
            if (keepAwakeStatus_) {
                const std::string_view key = enabled ? std::string_view{ "keepAwake.status.awaiting" }
                                                     : std::string_view{ "keepAwake.status.disabled" };
                // Waiting and off are both neutral.
                telaviva::host::UpdateStatusLine(keepAwakeStatus_, telaviva::host::StatusKind::Neutral, loc(key));
            }
            setKeepAwakeTimerRunning(enabled);
        });
        const auto keepAwakeRow = telaviva::host::MakeSettingRow(L"coffee", keepAwakeHeader, loc("keepAwake.help"), keepAwakeSwitch, keepAwakeStatus_);
        const auto keepAwakeMonitoring = telaviva::host::MakeChildRow(loc("keepAwake.monitoringTitle"), loc("keepAwake.monitoring"), nullptr);
        RowsPanel().Children().Append(telaviva::host::MakeSettingGroup(keepAwakeRow, { keepAwakeMonitoring }));
        // updateKeepAwakeStatus sets its kind and text from the host state.
        updateKeepAwakeStatus(keepAwakeOn);
        // Only while the page is shown; a rebuild before the page loads starts the refresh from Loaded.
        setKeepAwakeTimerRunning(keepAwakeOn && IsLoaded());

        // Absence: the switch, the action taken after a confirmed absence, and the wait before it. The action and the
        // wait are editable only while the switch is on, as the presence threshold is only editable while presence protection is on.
        RowsPanel().Children().Append(telaviva::host::MakeSectionHeader(loc("absence.title")));
        const bool lockOn = settings.lock_on_absence;
        const winrt::hstring lockHeader = loc("absence.toggle");
        xc::ToggleSwitch lockSwitch = makeSwitch(lockOn, lockHeader);
        lockSwitch.Toggled([this](auto const& sender, auto const&) {
            const bool enabled = sender.as<xc::ToggleSwitch>().IsOn();
            if (absenceActionBox_) {
                absenceActionBox_.IsEnabled(enabled);
            }
            if (lockDelayBox_) {
                lockDelayBox_.IsEnabled(enabled);
            }
            edit([enabled](telaviva::SettingsDraft& draft) { draft.lockOnAbsence = enabled; });
        });
        const auto lockRow = telaviva::host::MakeSettingRow(L"lock", lockHeader, loc("absence.help"), lockSwitch);

        // The action is lock (index 0) or screensaver (index 1), in the order of the items added below.
        const winrt::hstring absenceActionHeader = loc("absence.action");
        absenceActionBox_ = xc::ComboBox{};
        xaml::Automation::AutomationProperties::SetName(absenceActionBox_, absenceActionHeader);
        absenceActionBox_.SelectionChanged([this](auto const& sender, auto const&) {
            if (suppress_ || !host_) {
                return;
            }
            const int index = sender.as<xc::ComboBox>().SelectedIndex();
            if (index < 0 || index > 1) {
                return;
            }
            const std::string action = index == 1 ? "screensaver" : "lock";
            edit([action](telaviva::SettingsDraft& draft) { draft.absenceAction = action; });
        });
        // suppress_ keeps the programmatic population and selection from submitting a change.
        suppress_ = true;
        absenceActionBox_.Items().Append(winrt::box_value(loc("absence.actionLock")));
        absenceActionBox_.Items().Append(winrt::box_value(loc("absence.actionScreensaver")));
        absenceActionBox_.SelectedIndex(settings.absence_action == "screensaver" ? 1 : 0);
        suppress_ = false;
        absenceActionBox_.IsEnabled(lockOn);

        auto lockDelay = telaviva::host::MakeNumberBox(kLockDelayMin, kLockDelayMax, settings.lock_delay_s, 1.0, L"s");
        lockDelayBox_ = lockDelay.box;
        lockDelayBox_.IsEnabled(lockOn);
        xaml::Automation::AutomationProperties::SetName(lockDelayBox_, loc("absence.delay"));
        // The explanation is only a help text: the attached row shows the wait by its title alone.
        xaml::Automation::AutomationProperties::SetHelpText(lockDelayBox_, loc("absence.delayHelp"));
        lockDelayBox_.ValueChanged([this](xc::NumberBox const&, xc::NumberBoxValueChangedEventArgs const& args) {
            const double value = args.NewValue();
            // Not a number: the box keeps its last valid value and nothing is saved.
            if (std::isnan(value)) {
                return;
            }
            // The core stores whole seconds. Clamping before the rounding keeps std::lround in range; the bounds
            // are whole numbers, so this equals rounding and then clamping.
            const double seconds = static_cast<double>(std::lround(std::clamp(value, kLockDelayMin, kLockDelayMax)));
            edit([seconds](telaviva::SettingsDraft& draft) { draft.lockDelayS = seconds; });
        });
        const auto absenceActionRow = telaviva::host::MakeChildRow(absenceActionHeader, winrt::hstring{}, absenceActionBox_);
        const auto lockDelayRow = telaviva::host::MakeChildRow(loc("absence.delay"), winrt::hstring{}, lockDelay.element);
        RowsPanel().Children().Append(telaviva::host::MakeSettingGroup(lockRow, { absenceActionRow, lockDelayRow }));

        // Monitors in protection: one row per monitor and the Laptop screen, filled by buildMonitorRows.
        RowsPanel().Children().Append(telaviva::host::MakeSectionHeader(loc("protection.monitors.title")));
        monitorsPanel_ = xc::StackPanel{};
        monitorsPanel_.Spacing(4);
        RowsPanel().Children().Append(monitorsPanel_);
        RowsPanel().Children().Append(telaviva::host::MakeCaption(loc("protection.monitors.help")));

        // Camera: the picker with its status in the row, filled below from the latest snapshot.
        RowsPanel().Children().Append(telaviva::host::MakeSectionHeader(loc("camera")));

        cameraBox_ = xc::ComboBox{};
        xaml::Automation::AutomationProperties::SetName(cameraBox_, loc("camera"));
        // The display note has no caption on this page now, so it stays on the picker as help text.
        xaml::Automation::AutomationProperties::SetHelpText(cameraBox_, loc("displayHelp"));
        cameraBox_.SelectionChanged([this](auto const& sender, auto const&) {
            if (suppress_ || !host_) {
                return;
            }
            const int index = sender.as<xc::ComboBox>().SelectedIndex();
            if (index < 0 || index > static_cast<int>(cameras_.size())) {
                return;
            }
            // Index 0 is the default camera, which clears the selection.
            std::optional<std::string> id;
            if (index > 0) {
                id = cameras_[static_cast<std::size_t>(index - 1)].id;
            }
            host_->submit(telaviva::buildSelectCameraPayload(id));
        });

        // Camera status line inside the row: a dot and the status. updateCameraStatus sets its kind and text on every poll.
        cameraStatus_ = telaviva::host::MakeStatusLine(telaviva::host::StatusKind::Neutral, winrt::hstring{}, true);
        RowsPanel().Children().Append(telaviva::host::MakeSettingRow(L"camera", loc("camera"), loc("cameraHelp"), cameraBox_, cameraStatus_));

        // Infrared presence: its own row after the camera, shown only while the camera has an infrared sensor (updateInfrared).
        const winrt::hstring infraredHeader = loc("infrared.toggle");
        xc::ToggleSwitch infraredSwitch = makeSwitch(settings.infrared_presence, infraredHeader);
        infraredSwitch.Toggled([this](auto const& sender, auto const&) {
            const bool enabled = sender.as<xc::ToggleSwitch>().IsOn();
            edit([enabled](telaviva::SettingsDraft& draft) { draft.infraredPresence = enabled; });
        });
        // Infrared status line inside the row: a dot and the infrared state. updateInfrared sets its kind and text and hides it when there is none.
        infraredStatus_ = telaviva::host::MakeStatusLine(telaviva::host::StatusKind::Neutral, winrt::hstring{}, true);
        infraredRow_ = telaviva::host::MakeSettingRow(L"eye", infraredHeader, loc("infrared.help"), infraredSwitch, infraredStatus_);
        RowsPanel().Children().Append(infraredRow_);

        // Fills everything from the latest snapshot, the same data the poll reads from.
        cameras_ = pickerCameras(host_ ? host_->cameras() : std::vector<telaviva::CameraInfo>{});
        fillCameraBox(settings.selected_camera_id);
        buildMonitorRows(snapshot);
        updateCameraStatus(snapshot);
        updateInfrared(snapshot);
    }

    void GeneralPage::edit(const std::function<void(telaviva::SettingsDraft&)>& change)
    {
        if (!host_) {
            return;
        }
        auto draft = telaviva::draftFromSnapshotSettings(host_->currentSettings());
        change(draft);
        host_->submit(telaviva::buildSettingsPayload(draft));
    }

    void GeneralPage::notifyLanguageChanged()
    {
        if (!onLanguageChanged_) {
            return;
        }
        // Deferred past the picker's change handler: the callback rebuilds this page, including the picker raising it.
        DispatcherQueue().TryEnqueue([callback = onLanguageChanged_] { callback(); });
    }

    void GeneralPage::startPolling()
    {
        if (!poll_) {
            poll_ = DispatcherQueue().CreateTimer();
            poll_.Interval(winrt::Windows::Foundation::TimeSpan{ kOneSecondTicks });
            poll_.Tick([this](auto const&, auto const&) { onPoll(); });
        }
        poll_.Start();
    }

    void GeneralPage::onPoll()
    {
        if (!host_) {
            return;
        }
        const telaviva::Snapshot snapshot = host_->latestSnapshot();
        if (builtRevision_ == 0 && snapshot.revision != 0) {
            // Built before the first snapshot arrived, so the controls hold placeholder values.
            RefreshStrings();
            return;
        }
        syncCameras(snapshot.settings.selected_camera_id);
        updateCameraStatus(snapshot);
        updateInfrared(snapshot);
        if (monitorSignature(snapshot) != monitorSignature_) {
            buildMonitorRows(snapshot);
        }
        syncMonitoredDisplay(snapshot);
    }

    void GeneralPage::reloadCameras()
    {
        if (!host_) {
            return;
        }
        telaviva::host::ISettingsHost* host = host_;
        // Enumeration blocks on WinRT calls, so it runs on the thread pool; the poll reads the cache.
        winrt::Windows::System::Threading::ThreadPool::RunAsync([host](auto const&) { host->refreshCameras(); });
    }

    void GeneralPage::syncCameras(const std::optional<std::string>& selected)
    {
        std::vector<telaviva::CameraInfo> found = pickerCameras(host_->cameras());
        if (sameCameras(found, cameras_)) {
            return;
        }
        cameras_ = std::move(found);
        fillCameraBox(selected);
    }

    void GeneralPage::fillCameraBox(const std::optional<std::string>& selected)
    {
        if (!cameraBox_) {
            return;
        }
        // Defensive: one item per id, so the index-to-camera mapping stays one to one.
        cameras_ = telaviva::dedupeCameras(cameras_, {});
        // suppress_ keeps the programmatic selection from submitting a change.
        suppress_ = true;
        cameraBox_.Items().Clear();
        cameraBox_.Items().Append(winrt::box_value(loc("cameraPicker")));
        for (std::size_t i = 0; i < cameras_.size(); ++i) {
            cameraBox_.Items().Append(winrt::box_value(winrt::hstring{ cameras_[i].name }));
        }
        // An id missing from the list (unplugged camera) shows the default item; the stored setting is left as is.
        const std::optional<std::size_t> found = telaviva::findCameraIndex(cameras_, selected);
        cameraBox_.SelectedIndex(found ? static_cast<int>(*found) + 1 : 0);
        suppress_ = false;
    }

    void GeneralPage::updateCameraStatus(const telaviva::Snapshot& snapshot)
    {
        // The status key, the kind and the sensor suffix come from the helper, which the flyout's camera line also uses.
        const telaviva::CameraStatusText status = telaviva::cameraStatusText(snapshot.camera);
        const std::wstring statusText = telaviva::host::Str("cameraStatus." + status.statusKey);
        // A face or absence read from infrared ends with the sensor name in parentheses.
        std::wstring suffix;
        if (status.sensorSuffixKey) {
            suffix = L" (" + telaviva::host::Str(*status.sensorSuffixKey) + L")";
        }
        // The warning shows the full "Camera: status" line; the camera row shows the status alone, capitalized.
        const winrt::hstring line{ telaviva::host::Str("camera") + L": " + statusText + suffix };
        std::wstring rowText = statusText;
        if (!rowText.empty()) {
            rowText[0] = static_cast<wchar_t>(std::towupper(rowText[0]));
        }
        rowText += suffix;

        // Denied, busy, unavailable and error open the warning; only denial links to the Windows setting.
        telaviva::host::UpdateStatusLine(cameraStatus_, hostStatusKind(status.statusKind), winrt::hstring{ rowText });
        cameraInfoBar_.Message(line);
        cameraInfoBar_.IsOpen(status.attention);
        cameraLink_.Visibility(status.statusKey == "permission" ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
    }

    void GeneralPage::updateInfrared(const telaviva::Snapshot& snapshot)
    {
        if (!infraredRow_ || !infraredStatus_) {
            return;
        }
        // The switch row appears only while the selected camera reports an infrared source.
        infraredRow_.Visibility(snapshot.camera.infraredAvailable ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);

        // The line's text and dot come from the helper. It is hidden for off and none, which have no key.
        const telaviva::CameraStatusText status = telaviva::cameraStatusText(snapshot.camera);
        if (!status.infraredKey) {
            infraredStatus_.Visibility(xaml::Visibility::Collapsed);
            return;
        }
        telaviva::host::UpdateStatusLine(infraredStatus_, hostStatusKind(status.infraredKind), loc(*status.infraredKey));
        infraredStatus_.Visibility(xaml::Visibility::Visible);
    }

    void GeneralPage::buildMonitorRows(const telaviva::Snapshot& snapshot)
    {
        monitorSignature_ = monitorSignature(snapshot);
        monitorsPanel_.Children().Clear();
        if (snapshot.monitors.empty()) {
            monitorsPanel_.Children().Append(telaviva::host::MakeCaption(loc("protection.monitors.none")));
        }

        const auto& disabled = snapshot.settings.protection_disabled;
        for (const auto& monitor : snapshot.monitors) {
            const std::string id = monitor.id;
            const winrt::hstring name = utf8(monitor.name.empty() ? monitor.id : monitor.name);

            // Protected unless listed in protection_disabled. Each change writes the full set.
            xc::ToggleSwitch toggle = makeSwitch(disabled.count(id) == 0, name);
            toggle.Toggled([this, id](auto const& sender, auto const&) {
                const bool enabled = sender.as<xc::ToggleSwitch>().IsOn();
                edit([id, enabled](telaviva::SettingsDraft& draft) {
                    if (enabled) {
                        draft.protectionDisabled.erase(id);
                    } else {
                        draft.protectionDisabled.insert(id);
                    }
                });
            });
            monitorsPanel_.Children().Append(telaviva::host::MakeSettingRow(L"monitor", name, loc("protection.monitor.subtitle"), toggle));
        }

        // The built-in screen, listed only under the visibility rule. Its automatic brightness option is an attached row.
        if (telaviva::builtinEntryVisible(snapshot.builtinProtection)) {
            const auto& settings = snapshot.settings;
            const std::string builtinId = telaviva::kBuiltinDisplayId;
            const winrt::hstring builtinName = loc("builtin.name");

            // Protected unless listed in protection_disabled, as for the monitors. Each change writes the full set.
            const bool builtinProtected = telaviva::isMonitorProtected(disabled, builtinId);
            xc::ToggleSwitch builtinToggle = makeSwitch(builtinProtected, builtinName);
            builtinToggle.Toggled([this, builtinId](auto const& sender, auto const&) {
                const bool enabled = sender.as<xc::ToggleSwitch>().IsOn();
                edit([builtinId, enabled](telaviva::SettingsDraft& draft) {
                    if (enabled) {
                        draft.protectionDisabled.erase(builtinId);
                    } else {
                        draft.protectionDisabled.insert(builtinId);
                    }
                });
            });
            const auto builtinRow = telaviva::host::MakeSettingRow(L"laptop", builtinName, loc("builtin.protection.toggle.help"), builtinToggle);

            // Turns automatic brightness off while the built-in screen is protected. It is its own setting, not part of the monitor set.
            xc::ToggleSwitch optionToggle = makeSwitch(settings.builtin_auto_brightness_off_on_protection, loc("builtin.protection.option.title"));
            optionToggle.Toggled([this](auto const& sender, auto const&) {
                const bool enabled = sender.as<xc::ToggleSwitch>().IsOn();
                edit([enabled](telaviva::SettingsDraft& draft) { draft.builtinAutoBrightnessOffOnProtection = enabled; });
            });
            const auto optionRow = telaviva::host::MakeChildRow(
                loc("builtin.protection.option.title"), loc("builtin.protection.option.help"), optionToggle);
            monitorsPanel_.Children().Append(telaviva::host::MakeSettingGroup(builtinRow, { optionRow }));
        }
    }

    void GeneralPage::fillMonitoredBox(const telaviva::Snapshot& snapshot)
    {
        if (!monitoredBox_) {
            return;
        }
        monitoredItems_ = telaviva::monitoredDisplayItems(snapshot.monitors, snapshot.builtinProtection);
        monitoredPickerSignature_ = monitoredPickerSignature(snapshot);
        // suppress_ keeps the programmatic refill and selection from submitting a change.
        suppress_ = true;
        monitoredBox_.Items().Clear();
        for (const auto& item : monitoredItems_) {
            monitoredBox_.Items().Append(winrt::box_value(monitoredDisplayLabel(item, snapshot.monitors)));
        }
        monitoredBox_.SelectedIndex(telaviva::selectedMonitoredDisplayIndex(monitoredItems_, snapshot.settings.monitored_display_id));
        suppress_ = false;
    }

    void GeneralPage::syncMonitoredDisplay(const telaviva::Snapshot& snapshot)
    {
        if (!monitoredBox_) {
            return;
        }
        if (monitoredPickerSignature(snapshot) != monitoredPickerSignature_) {
            fillMonitoredBox(snapshot);
        } else {
            const int selected = telaviva::selectedMonitoredDisplayIndex(monitoredItems_, snapshot.settings.monitored_display_id);
            if (monitoredBox_.SelectedIndex() != selected) {
                suppress_ = true;
                monitoredBox_.SelectedIndex(selected);
                suppress_ = false;
            }
        }
        // The threshold follows the monitored display only when it changes, so a value being typed is not overwritten.
        if (telaviva::thresholdTargetId(snapshot.monitoredDisplay) != thresholdTarget_) {
            refreshThreshold(snapshot);
        }
    }

    void GeneralPage::refreshThreshold(const telaviva::Snapshot& snapshot)
    {
        thresholdTarget_ = telaviva::thresholdTargetId(snapshot.monitoredDisplay);
        if (!thresholdBox_) {
            return;
        }
        // suppress_ keeps the refreshed value from being saved back.
        suppress_ = true;
        thresholdBox_.Value(presenceThresholdFor(snapshot.settings, thresholdTarget_));
        suppress_ = false;
    }

    void GeneralPage::updateKeepAwakeStatus(bool on)
    {
        if (!keepAwakeStatus_) {
            return;
        }
        // Off always reads as the disabled text; on shows the host's state, or the disabled text with no host.
        const std::string state = (on && host_ != nullptr) ? host_->keepAwakeStatus() : std::string("disabled");
        telaviva::host::UpdateStatusLine(keepAwakeStatus_, keepAwakeKind(state), loc("keepAwake.status." + state));
    }

    void GeneralPage::setKeepAwakeTimerRunning(bool running)
    {
        if (!running) {
            if (keepAwakeTimer_) {
                keepAwakeTimer_.Stop();
            }
            return;
        }
        if (!keepAwakeTimer_) {
            // Created once and reused, so rebuilding the rows never adds a second tick handler.
            keepAwakeTimer_ = DispatcherQueue().CreateTimer();
            keepAwakeTimer_.Interval(winrt::Windows::Foundation::TimeSpan{ kTwoSecondsTicks });
            // The timer runs only while the switch is on, so the tick always reports the on state.
            keepAwakeTimer_.Tick([this](auto const&, auto const&) { updateKeepAwakeStatus(true); });
        }
        keepAwakeTimer_.Start();
    }
}
