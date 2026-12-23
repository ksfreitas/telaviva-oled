// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "ProtectionPage.xaml.h"
#include "Host/SettingRow.h"
#include "Host/SettingsPageSupport.h"
#include "Host/Strings.h"
#include "Platform/MonitoredDisplayRules.h"
#include "Platform/ProtectionRules.h"
#include "Platform/SettingsLayoutRules.h"
#include "Platform/SettingsModel.h"

#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.NumberFormatting.h>
#include <winrt/Windows.System.UserProfile.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#if __has_include("ProtectionPage.g.cpp")
#include "ProtectionPage.g.cpp"
#endif

namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;
namespace xc = winrt::Microsoft::UI::Xaml::Controls;

using telaviva::host::fillPlaceholder;
using telaviva::host::indexOfLocale;
using telaviva::host::kLocaleCount;
using telaviva::host::kLocales;
using telaviva::host::loc;
using telaviva::host::makeSwitch;
using telaviva::host::utf8;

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

// The display the presence threshold belongs to, by the name its caption shows. Empty when the caption is hidden:
// no display is resolved, or the monitor is not connected.
winrt::hstring thresholdDisplayName(const std::string& target, const std::vector<telaviva::MonitorSnapshot>& monitors)
{
    if (target.empty()) {
        return {};
    }
    if (target == telaviva::kBuiltinDisplayId) {
        return loc("builtin.name");
    }
    for (const auto& monitor : monitors) {
        if (monitor.id == target) {
            return utf8(monitor.name.empty() ? monitor.id : monitor.name);
        }
    }
    return {};
}

// Sets the threshold caption to the "Saved for the monitored display: {0}" text with the name in place of {0}.
// A caption with no name is hidden.
void setThresholdCaption(const winrt::Microsoft::UI::Xaml::FrameworkElement& caption, const winrt::hstring& name)
{
    if (name.empty()) {
        caption.Visibility(xaml::Visibility::Collapsed);
        return;
    }
    const std::wstring value{ name.c_str(), name.size() };
    const std::wstring text = fillPlaceholder(telaviva::host::Str("presenceMinBrightnessForDisplay"), L"{0}", value);
    caption.as<xc::TextBlock>().Text(winrt::hstring{ text });
    caption.Visibility(xaml::Visibility::Visible);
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

}  // namespace

namespace winrt::TelaViva::implementation
{
    ProtectionPage::ProtectionPage()
    {
        InitializeComponent();
        // The host arrives after construction, so the settings load when the page is first shown.
        Loaded([this](auto const&, auto const&) {
            tryLoad();
            startPolling();
            // Restarts the keep-awake refresh when the page is shown again with the switch on.
            setKeepAwakeTimerRunning(host_ && host_->currentSettings().keep_awake_with_presence);
            // Programmatic focus on the first control, so arriving from the navigation pane lands in the page.
            if (presenceSwitch_) {
                static_cast<void>(presenceSwitch_.Focus(xaml::FocusState::Programmatic));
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

    void ProtectionPage::SetHost(telaviva::host::ISettingsHost* host)
    {
        host_ = host;
        tryLoad();
    }

    void ProtectionPage::tryLoad()
    {
        // Loads once: later changes made elsewhere are not picked up, as on macOS.
        if (loaded_ || !host_ || !IsLoaded()) {
            return;
        }
        loaded_ = true;
        RefreshStrings();
    }

    void ProtectionPage::RefreshStrings()
    {
        PageTitle().Text(loc("settings.tab.protection"));

        // Rebuilt rather than edited in place: the row helper does not expose its header text.
        // The selections live in members, so a rebuild keeps them.
        RowsPanel().Children().Clear();
        const telaviva::Snapshot snapshot = host_ ? host_->latestSnapshot() : telaviva::Snapshot{};
        const telaviva::SettingsSnapshot& settings = snapshot.settings;
        builtRevision_ = snapshot.revision;
        monitorSignature_.clear();
        // The return interval's number format follows the stored language, as the General page's picker does.
        localeIndex_ = indexOfLocale(settings.locale);

        // OLED protection: the presence switch and the screensaver switch. The first section has no top gap.
        RowsPanel().Children().Append(telaviva::host::MakeSectionHeader(loc("protection.title"), true));

        const bool presenceOn = settings.presence_protection_enabled;
        const winrt::hstring presenceHeader = loc("presence");
        xc::ToggleSwitch presenceSwitch = makeSwitch(presenceOn, presenceHeader);
        presenceSwitch_ = presenceSwitch;
        presenceSwitch.Toggled([this](auto const& sender, auto const&) {
            const bool enabled = sender.as<xc::ToggleSwitch>().IsOn();
            if (thresholdBox_) {
                thresholdBox_.IsEnabled(enabled);
            }
            // The absence switch needs presence protection; its action and wait also need the absence switch on.
            const bool absenceOn = lockSwitch_ && lockSwitch_.IsOn();
            if (lockSwitch_) {
                lockSwitch_.IsEnabled(enabled);
            }
            const bool absenceControls = telaviva::absenceControlsEnabled(absenceOn, enabled);
            if (absenceActionBox_) {
                absenceActionBox_.IsEnabled(absenceControls);
            }
            if (lockDelayBox_) {
                lockDelayBox_.IsEnabled(absenceControls);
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
        // Names the display the value belongs to, under the description. refreshThreshold updates it when the display changes.
        thresholdCaption_ = telaviva::host::MakeCaption(winrt::hstring{});
        setThresholdCaption(thresholdCaption_, thresholdDisplayName(thresholdTarget_, snapshot.monitors));
        RowsPanel().Children().Append(telaviva::host::MakeSettingRow(L"sun", loc("presenceMinBrightness"),
            loc("presenceMinBrightnessHelp"), threshold.element, thresholdCaption_));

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

        // Absence: the switch, the action taken after a confirmed absence, and the wait before it. The switch is editable
        // only while presence protection is on; the action and the wait only while presence protection and the switch are on.
        RowsPanel().Children().Append(telaviva::host::MakeSectionHeader(loc("absence.title")));
        const bool lockOn = settings.lock_on_absence;
        const winrt::hstring lockHeader = loc("absence.toggle");
        xc::ToggleSwitch lockSwitch = makeSwitch(lockOn, lockHeader);
        lockSwitch.IsEnabled(presenceOn);
        lockSwitch_ = lockSwitch;
        lockSwitch.Toggled([this](auto const& sender, auto const&) {
            const bool enabled = sender.as<xc::ToggleSwitch>().IsOn();
            // The action and the wait also need presence protection on.
            const bool presenceEnabled = presenceSwitch_ && presenceSwitch_.IsOn();
            const bool absenceControls = telaviva::absenceControlsEnabled(enabled, presenceEnabled);
            if (absenceActionBox_) {
                absenceActionBox_.IsEnabled(absenceControls);
            }
            if (lockDelayBox_) {
                lockDelayBox_.IsEnabled(absenceControls);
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
        absenceActionBox_.IsEnabled(telaviva::absenceControlsEnabled(lockOn, presenceOn));

        auto lockDelay = telaviva::host::MakeNumberBox(kLockDelayMin, kLockDelayMax, settings.lock_delay_s, 1.0, L"s");
        lockDelayBox_ = lockDelay.box;
        lockDelayBox_.IsEnabled(telaviva::absenceControlsEnabled(lockOn, presenceOn));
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

        // Fills the monitor rows from the latest snapshot, the same data the poll reads from.
        buildMonitorRows(snapshot);
    }

    void ProtectionPage::edit(const std::function<void(telaviva::SettingsDraft&)>& change)
    {
        telaviva::host::editSettings(host_, change);
    }

    void ProtectionPage::startPolling()
    {
        if (!poll_) {
            poll_ = DispatcherQueue().CreateTimer();
            poll_.Interval(winrt::Windows::Foundation::TimeSpan{ kOneSecondTicks });
            poll_.Tick([this](auto const&, auto const&) { onPoll(); });
        }
        poll_.Start();
    }

    void ProtectionPage::onPoll()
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
        if (monitorSignature(snapshot) != monitorSignature_) {
            buildMonitorRows(snapshot);
        }
        syncMonitoredDisplay(snapshot);
        // The flyout can change the built-in protection while the page is open, so the option and its notice follow on every poll.
        syncBuiltinOption(telaviva::isMonitorProtected(snapshot.settings.protection_disabled, telaviva::kBuiltinDisplayId));
    }

    void ProtectionPage::buildMonitorRows(const telaviva::Snapshot& snapshot)
    {
        monitorSignature_ = monitorSignature(snapshot);
        monitorsPanel_.Children().Clear();
        // The built-in row is listed under the visibility rule. The no-monitor caption would contradict a listed row, so it waits for both.
        const bool builtinListed = telaviva::builtinEntryVisible(snapshot.builtinProtection);
        // Rebuilt with its row below; left unset when the row is not listed, so the poll has nothing to update.
        builtinOptionToggle_ = nullptr;
        builtinNoticeCaption_ = nullptr;
        if (snapshot.monitors.empty() && !builtinListed) {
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
        if (builtinListed) {
            const auto& settings = snapshot.settings;
            const std::string builtinId = telaviva::kBuiltinDisplayId;
            const winrt::hstring builtinName = loc("builtin.name");

            // Protected unless listed in protection_disabled, as for the monitors. Each change writes the full set.
            const bool builtinProtected = telaviva::isMonitorProtected(disabled, builtinId);
            xc::ToggleSwitch builtinToggle = makeSwitch(builtinProtected, builtinName);
            builtinToggle.Toggled([this, builtinId](auto const& sender, auto const&) {
                const bool enabled = sender.as<xc::ToggleSwitch>().IsOn();
                // The option only matters while the built-in screen is protected, so it follows this switch at once.
                syncBuiltinOption(enabled);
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
            // The option and its notice are kept in members, so the toggle and the poll can update them.
            builtinOptionToggle_ = optionToggle;
            builtinNoticeCaption_ = telaviva::host::MakeCaption(winrt::hstring{});
            optionToggle.Toggled([this](auto const& sender, auto const&) {
                const bool enabled = sender.as<xc::ToggleSwitch>().IsOn();
                edit([enabled](telaviva::SettingsDraft& draft) { draft.builtinAutoBrightnessOffOnProtection = enabled; });
            });
            const auto optionRow = telaviva::host::MakeChildRow(
                loc("builtin.protection.option.title"), loc("builtin.protection.option.help"), optionToggle);
            // The option is usable only while the built-in screen is protected, so it starts disabled when protection is off.
            syncBuiltinOption(builtinProtected);
            monitorsPanel_.Children().Append(telaviva::host::MakeSettingGroup(builtinRow, { optionRow }));
            // Under the option's card, not inside its row: the row dims its text while the option is off, and a notice must stay readable.
            monitorsPanel_.Children().Append(builtinNoticeCaption_);
        }
    }

    void ProtectionPage::syncBuiltinOption(bool builtinProtected)
    {
        if (!builtinOptionToggle_) {
            return;
        }
        builtinOptionToggle_.IsEnabled(builtinProtected);
        // Asked from the host each time, so a notice raised by the retry timer shows without waiting for a snapshot.
        const std::wstring notice = host_ ? host_->builtInNoticeText() : std::wstring{};
        if (notice.empty()) {
            builtinNoticeCaption_.Visibility(xaml::Visibility::Collapsed);
            return;
        }
        builtinNoticeCaption_.as<xc::TextBlock>().Text(winrt::hstring{ notice });
        builtinNoticeCaption_.Visibility(xaml::Visibility::Visible);
    }

    void ProtectionPage::fillMonitoredBox(const telaviva::Snapshot& snapshot)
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

    void ProtectionPage::syncMonitoredDisplay(const telaviva::Snapshot& snapshot)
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

    void ProtectionPage::refreshThreshold(const telaviva::Snapshot& snapshot)
    {
        thresholdTarget_ = telaviva::thresholdTargetId(snapshot.monitoredDisplay);
        if (thresholdCaption_) {
            setThresholdCaption(thresholdCaption_, thresholdDisplayName(thresholdTarget_, snapshot.monitors));
        }
        if (!thresholdBox_) {
            return;
        }
        // suppress_ keeps the refreshed value from being saved back.
        suppress_ = true;
        thresholdBox_.Value(presenceThresholdFor(snapshot.settings, thresholdTarget_));
        suppress_ = false;
    }

    void ProtectionPage::updateKeepAwakeStatus(bool on)
    {
        if (!keepAwakeStatus_) {
            return;
        }
        // Off always reads as the disabled text; on shows the host's state, or the disabled text with no host.
        const std::string state = (on && host_ != nullptr) ? host_->keepAwakeStatus() : std::string("disabled");
        telaviva::host::UpdateStatusLine(keepAwakeStatus_, keepAwakeKind(state), loc("keepAwake.status." + state));
    }

    void ProtectionPage::setKeepAwakeTimerRunning(bool running)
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
