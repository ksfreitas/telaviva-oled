// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "SensorsPage.xaml.h"
#include "AddSensorDialog.xaml.h"
#include "Host/SensorPageSupport.h"
#include "Host/SettingRow.h"
#include "Host/SettingsPageSupport.h"
#include "Host/Strings.h"
#include "Platform/HaApi.h"
#include "Platform/SensorSettings.h"
#include "Platform/SettingsModel.h"

#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Windows.System.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#if __has_include("SensorsPage.g.cpp")
#include "SensorsPage.g.cpp"
#endif

namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;
namespace xc = winrt::Microsoft::UI::Xaml::Controls;

using telaviva::host::StatusKind;
using telaviva::host::loc;
using telaviva::host::makeSwitch;
using telaviva::host::utf8;

// The connection test looks at the browse session every 500 ms, and gives up after 15 s.
constexpr std::int64_t kTestIntervalTicks = 5'000'000;
constexpr int kTestTimeoutTicks = 30;
// The page refreshes its values once a second.
constexpr std::int64_t kPollIntervalTicks = 10'000'000;

// Removes ASCII spaces at both ends.
std::string trimmed(std::string text)
{
    const std::size_t first = text.find_first_not_of(' ');
    if (first == std::string::npos) {
        return std::string();
    }
    const std::size_t last = text.find_last_not_of(' ');
    return text.substr(first, last - first + 1);
}

// True when the address, as typed, uses plain http: the token then crosses the network unencrypted.
bool isPlainHttp(const std::string& address)
{
    constexpr std::string_view prefix = "http://";
    if (address.size() < prefix.size()) {
        return false;
    }
    for (std::size_t i = 0; i < prefix.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(address[i])) != prefix[i]) {
            return false;
        }
    }
    return true;
}

std::wstring wide(const winrt::hstring& text)
{
    return std::wstring(text.c_str(), text.size());
}

// Sets a switch in code without the change reaching its handler.
void setSwitchQuietly(bool& suppress, const xc::ToggleSwitch& toggle, bool on)
{
    suppress = true;
    toggle.IsOn(on);
    suppress = false;
}

StatusKind statusKindFor(telaviva::SensorStatus status)
{
    switch (status) {
    case telaviva::SensorStatus::Ok:
        return StatusKind::Ok;
    case telaviva::SensorStatus::Offline:
        return StatusKind::Warning;
    case telaviva::SensorStatus::Invalid:
        return StatusKind::Error;
    case telaviva::SensorStatus::Waiting:
        break;
    }
    return StatusKind::Neutral;
}

// The latest value of a sensor, or a waiting value when the snapshot does not list it.
telaviva::SensorValueSnapshot valueOf(const telaviva::Snapshot& snapshot, const std::string& id)
{
    for (const telaviva::SensorValueSnapshot& value : snapshot.sensors.values) {
        if (value.id == id) {
            return value;
        }
    }
    telaviva::SensorValueSnapshot waiting;
    waiting.id = id;
    return waiting;
}

const telaviva::SensorItem* findItem(const telaviva::SensorSettings& sensors, const std::string& id)
{
    for (const telaviva::SensorItem& item : sensors.items) {
        if (item.id == id) {
            return &item;
        }
    }
    return nullptr;
}

// Everything that changes the list rows: a change of order, name or kind rebuilds them; a change of value does not.
std::string sensorSignature(const telaviva::SensorSettings& sensors)
{
    std::string signature;
    for (const telaviva::SensorItem& item : sensors.items) {
        signature += item.id + '\n' + item.name + '\n' + (item.kind == telaviva::SensorKind::Boolean ? 'b' : 'n') + '\n';
    }
    return signature;
}

xaml::Style captionStyle()
{
    return xaml::Application::Current().Resources().Lookup(winrt::box_value(winrt::hstring{ L"CaptionTextBlockStyle" })).as<xaml::Style>();
}

}  // namespace

namespace winrt::TelaViva::implementation
{
    SensorsPage::SensorsPage()
    {
        InitializeComponent();
        Loaded([this](auto const&, auto const&) { startPolling(); });
        Unloaded([this](auto const&, auto const&) {
            if (poll_) {
                poll_.Stop();
            }
            // A test in progress ends with the page, so the browse session does not outlive it.
            stopTest();
        });
        RefreshStrings();
    }

    SensorsPage::~SensorsPage()
    {
        // Late results from the host check this flag before they touch the page.
        alive_->store(false);
    }

    void SensorsPage::SetHost(telaviva::host::ISettingsHost* host)
    {
        host_ = host;
    }

    void SensorsPage::RefreshStrings()
    {
        PageTitle().Text(loc("settings.tab.sensors"));

        // Rebuilt rather than edited in place, as the other pages do. The rebuild may move focus, which commits nothing.
        rebuilding_ = true;
        RowsPanel().Children().Clear();
        const telaviva::Snapshot snapshot = host_ ? host_->latestSnapshot() : telaviva::Snapshot{};
        const telaviva::SensorServerSettings server = snapshot.settings.sensors.server;
        builtRevision_ = snapshot.revision;
        rowsSignature_.clear();
        tokenKey_.clear();
        sensorRows_.clear();

        RowsPanel().Children().Append(telaviva::host::MakeSectionHeader(loc("sensors.server.title"), true));

        noticeBar_ = xc::InfoBar{};
        noticeBar_.Severity(xc::InfoBarSeverity::Warning);
        noticeBar_.IsClosable(true);
        noticeBar_.IsOpen(false);
        RowsPanel().Children().Append(noticeBar_);

        // The connection switch is the card. The fields, the test and the removal are attached rows under it.
        enabledSwitch_ = makeSwitch(server.enabled, loc("sensors.server.toggle"));
        enabledSwitch_.Toggled([this](auto const&, auto const&) {
            if (!suppress_ && !rebuilding_) {
                commitServer();
            }
        });
        const xaml::FrameworkElement serverCard =
            telaviva::host::MakeSettingRow(L"antenna", loc("sensors.server.toggle"), winrt::hstring{}, enabledSwitch_);
        std::vector<xaml::FrameworkElement> serverRows;

        // The address commits when it loses focus or when Enter is pressed. Its text is normalized by the core then.
        addressBox_ = xc::TextBox{};
        addressBox_.Width(260);
        // The placeholder is an example address, not a translated sentence, so it is not a resource key.
        addressBox_.PlaceholderText(L"http://homeassistant.local:8123");
        addressBox_.Text(utf8(server.url));
        xaml::Automation::AutomationProperties::SetName(addressBox_, loc("sensors.address.label"));
        addressBox_.TextChanged([this](auto const&, auto const&) {
            insecureBar_.IsOpen(isPlainHttp(trimmed(winrt::to_string(addressBox_.Text()))));
        });
        addressBox_.LostFocus([this](auto const&, auto const&) { commitServer(); });
        addressBox_.KeyDown([this](auto const&, xaml::Input::KeyRoutedEventArgs const& args) {
            if (args.Key() == winrt::Windows::System::VirtualKey::Enter) {
                commitServer();
            }
        });
        serverRows.push_back(telaviva::host::MakeChildRow(loc("sensors.address.label"), winrt::hstring{}, addressBox_));

        insecureBar_ = xc::InfoBar{};
        insecureBar_.Severity(xc::InfoBarSeverity::Warning);
        insecureBar_.IsClosable(false);
        insecureBar_.Message(loc("sensors.address.insecure"));
        insecureBar_.IsOpen(isPlainHttp(server.url));

        // The stored token is never shown: the box stays empty, and its placeholder says that one is saved.
        tokenBox_ = xc::PasswordBox{};
        tokenBox_.Width(260);
        xaml::Automation::AutomationProperties::SetName(tokenBox_, loc("sensors.token.label"));
        tokenBox_.LostFocus([this](auto const&, auto const&) { onTokenCommit(); });
        tokenBox_.KeyDown([this](auto const&, xaml::Input::KeyRoutedEventArgs const& args) {
            if (args.Key() == winrt::Windows::System::VirtualKey::Enter) {
                onTokenCommit();
            }
        });
        // Shown under the box while the saved token cannot be read. It stays hidden until the page reads the store.
        tokenLine_ = telaviva::host::MakeStatusLine(StatusKind::Warning, loc("sensors.token.unreadable"), true);
        tokenLine_.Visibility(xaml::Visibility::Collapsed);
        serverRows.push_back(telaviva::host::MakeChildRow(
            loc("sensors.token.label"), loc("sensors.token.help"), tokenBox_, tokenLine_));

        testButton_ = xc::Button{};
        testButton_.Content(winrt::box_value(loc("sensors.test.button")));
        testButton_.Click([this](auto const&, auto const&) { startTest(); });
        testLine_ = telaviva::host::MakeStatusLine(StatusKind::Neutral, winrt::hstring{}, true);
        testLine_.Visibility(xaml::Visibility::Collapsed);
        // The spinner sits in the dot's column of the line. It is shown, and the dot hidden, only while the test runs.
        testRing_ = xc::ProgressRing{};
        testRing_.Width(16);
        testRing_.Height(16);
        testRing_.IsActive(false);
        testRing_.Visibility(xaml::Visibility::Collapsed);
        xaml::Automation::AutomationProperties::SetAccessibilityView(testRing_, xaml::Automation::Peers::AccessibilityView::Raw);
        testLine_.as<xc::Grid>().Children().Append(testRing_);
        xc::Grid::SetColumn(testRing_, 0);
        serverRows.push_back(telaviva::host::MakeChildRow(loc("sensors.test.button"), winrt::hstring{}, testButton_, testLine_));

        removeServerButton_ = xc::Button{};
        removeServerButton_.Content(winrt::box_value(loc("sensors.server.remove")));
        removeServerButton_.Click([this](auto const&, auto const&) { onRemoveServer(); });
        serverRows.push_back(telaviva::host::MakeChildRow(loc("sensors.server.remove"), winrt::hstring{}, removeServerButton_));
        RowsPanel().Children().Append(telaviva::host::MakeSettingGroup(serverCard, serverRows));

        // The insecure notice and the connection state follow the card.
        RowsPanel().Children().Append(insecureBar_);
        stateLine_ = telaviva::host::MakeStatusLine(StatusKind::Neutral, winrt::hstring{}, false);
        RowsPanel().Children().Append(stateLine_);
        errorLine_ = telaviva::host::MakeStatusLine(StatusKind::Warning, winrt::hstring{}, false);
        errorLine_.Visibility(xaml::Visibility::Collapsed);
        RowsPanel().Children().Append(errorLine_);

        RowsPanel().Children().Append(telaviva::host::MakeSectionHeader(loc("sensors.list.title"), false));
        sensorsPanel_ = xc::StackPanel{};
        sensorsPanel_.Spacing(12);
        RowsPanel().Children().Append(sensorsPanel_);

        addSensorButton_ = xc::Button{};
        addSensorButton_.Content(winrt::box_value(loc("sensors.add.open")));
        addSensorButton_.Click([this](auto const&, auto const&) { onAddSensor(); });
        RowsPanel().Children().Append(addSensorButton_);

        rebuilding_ = false;
        syncServerState(snapshot);
        buildSensorRows(snapshot);
    }

    void SensorsPage::startPolling()
    {
        if (!poll_) {
            poll_ = DispatcherQueue().CreateTimer();
            poll_.Interval(winrt::Windows::Foundation::TimeSpan{ kPollIntervalTicks });
            poll_.Tick([this](auto const&, auto const&) { onPoll(); });
        }
        poll_.Start();
    }

    void SensorsPage::onPoll()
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
        syncServerState(snapshot);
        if (sensorSignature(snapshot.settings.sensors) != rowsSignature_) {
            buildSensorRows(snapshot);
        } else {
            updateSensorRows(snapshot);
        }
    }

    // Copies the connection state and the switches that follow the settings. The address text is left as the user typed it.
    void SensorsPage::syncServerState(const telaviva::Snapshot& snapshot)
    {
        if (!enabledSwitch_) {
            return;
        }
        const telaviva::SensorServerSettings& server = snapshot.settings.sensors.server;
        const telaviva::SensorStateSnapshot& state = snapshot.sensors;
        if (enabledSwitch_.IsOn() != server.enabled) {
            setSwitchQuietly(suppress_, enabledSwitch_, server.enabled);
        }

        const bool connected = server.enabled && state.connection == telaviva::HaConnection::Connected;
        StatusKind kind = StatusKind::Neutral;
        if (connected) {
            kind = StatusKind::Ok;
        } else if (server.enabled && state.error) {
            kind = StatusKind::Warning;
        }
        telaviva::host::UpdateStatusLine(
            stateLine_, kind, loc(telaviva::host::connectionStateKey(server.enabled, state.connection)));

        const std::string_view errorKey =
            server.enabled && state.error ? telaviva::host::connectionErrorKey(*state.error) : std::string_view{};
        if (errorKey.empty()) {
            errorLine_.Visibility(xaml::Visibility::Collapsed);
        } else {
            telaviva::host::UpdateStatusLine(errorLine_, StatusKind::Warning, loc(errorKey));
            errorLine_.Visibility(xaml::Visibility::Visible);
        }

        // The Add sensor dialog shares the browse session with the connection test, so it waits for the test to end.
        addSensorButton_.IsEnabled(server.enabled && !testing_);
        testButton_.IsEnabled(server.enabled && !server.url.empty() && !testing_);
        updateTokenPlaceholder(server);
    }

    void SensorsPage::updateTokenPlaceholder(const telaviva::SensorServerSettings& server)
    {
        if (!host_) {
            return;
        }
        if (server.url == tokenKey_) {
            return;
        }
        tokenKey_ = server.url;
        showTokenStatus(server.url.empty() ? telaviva::SensorTokenStatus::Absent : host_->sensorTokenStatus(server.url));
    }

    void SensorsPage::showTokenStatus(telaviva::SensorTokenStatus status)
    {
        tokenBox_.PlaceholderText(
            status == telaviva::SensorTokenStatus::Present ? loc("sensors.token.saved") : winrt::hstring{});
        tokenLine_.Visibility(
            status == telaviva::SensorTokenStatus::Unreadable ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
    }

    void SensorsPage::buildSensorRows(const telaviva::Snapshot& snapshot)
    {
        sensorsPanel_.Children().Clear();
        sensorRows_.clear();
        rowsSignature_ = sensorSignature(snapshot.settings.sensors);
        const std::vector<telaviva::SensorItem>& items = snapshot.settings.sensors.items;
        if (items.empty()) {
            sensorsPanel_.Children().Append(telaviva::host::MakeCaption(loc("sensors.empty")));
            return;
        }

        const std::uint64_t now = host_ ? host_->sensorNowMs() : 0;
        for (const telaviva::SensorItem& item : items) {
            const telaviva::SensorValueSnapshot value = valueOf(snapshot, item.id);
            SensorRow row;
            row.id = item.id;
            row.valueLine = telaviva::host::MakeStatusLine(
                statusKindFor(value.status), winrt::hstring{ telaviva::host::sensorValueText(value, item.kind, snapshot.settings.locale) }, true);
            row.receivedText = xc::TextBlock{};
            row.receivedText.Text(winrt::hstring{ telaviva::host::receivedText(value, now) });
            row.receivedText.Style(captionStyle());

            xc::StackPanel details;
            details.Spacing(4);
            details.Children().Append(row.valueLine);
            details.Children().Append(row.receivedText);

            xc::Button renameButton;
            // The button opens the rename dialog, so its label has an ellipsis. The dialog keeps the plain key.
            renameButton.Content(winrt::box_value(loc("sensors.renameButton")));
            renameButton.Click([this, id = item.id](auto const&, auto const&) { onRename(id); });
            xc::Button removeButton;
            removeButton.Content(winrt::box_value(loc("sensors.remove.button")));
            removeButton.Click([this, id = item.id](auto const&, auto const&) { onRemove(id); });
            xc::StackPanel buttons;
            buttons.Orientation(xc::Orientation::Horizontal);
            buttons.Spacing(8);
            buttons.Children().Append(renameButton);
            buttons.Children().Append(removeButton);

            const winrt::hstring kind =
                loc(item.kind == telaviva::SensorKind::Boolean ? "sensors.kind.boolean" : "sensors.kind.number");
            sensorsPanel_.Children().Append(telaviva::host::MakeSettingRow(L"chip", utf8(item.name), kind, buttons, details));
            sensorRows_.push_back(row);
        }
    }

    // Called only when the rows match the settings, so row i is item i.
    void SensorsPage::updateSensorRows(const telaviva::Snapshot& snapshot)
    {
        const std::uint64_t now = host_ ? host_->sensorNowMs() : 0;
        const std::vector<telaviva::SensorItem>& items = snapshot.settings.sensors.items;
        for (std::size_t i = 0; i < sensorRows_.size() && i < items.size(); ++i) {
            const telaviva::SensorValueSnapshot value = valueOf(snapshot, items[i].id);
            telaviva::host::UpdateStatusLine(sensorRows_[i].valueLine, statusKindFor(value.status),
                winrt::hstring{ telaviva::host::sensorValueText(value, items[i].kind, snapshot.settings.locale) });
            sensorRows_[i].receivedText.Text(winrt::hstring{ telaviva::host::receivedText(value, now) });
        }
    }

    // Reads the server fields. The typed address is normalized by the core. A refused address stays in its box with its reason
    // shown, and an empty address with the server on is refused too: the typed text is never replaced by the saved one.
    // An empty address is allowed only with the server off, and clears the address.
    std::optional<telaviva::SensorServerSettings> SensorsPage::readServerFields(const telaviva::SensorServerSettings& base)
    {
        telaviva::SensorServerSettings next = base;
        next.enabled = enabledSwitch_.IsOn();

        const std::string typed = trimmed(winrt::to_string(addressBox_.Text()));
        if (typed.empty()) {
            if (next.enabled) {
                showNotice("sensors.needAddress");
                setSwitchQuietly(suppress_, enabledSwitch_, false);
                return std::nullopt;
            }
            next.url.clear();
        } else {
            const std::optional<std::string> url = telaviva::normalizeHaAddress(typed);
            if (!url) {
                showNotice("sensors.address.invalid");
                return std::nullopt;
            }
            next.url = *url;
        }
        // The normalized form replaces what the user typed, so the address always reads as the core keeps it.
        addressBox_.Text(utf8(next.url));
        insecureBar_.IsOpen(isPlainHttp(next.url));
        clearNotice();
        return next;
    }

    // Submits the server fields in one settings update. A changed address takes the token of the old one with it.
    bool SensorsPage::commitServer()
    {
        if (!host_ || rebuilding_) {
            return false;
        }
        const telaviva::SensorSettings base = host_->latestSnapshot().settings.sensors;
        const std::optional<telaviva::SensorServerSettings> next = readServerFields(base.server);
        if (!next) {
            return false;
        }
        const telaviva::SensorServerSettings& old = base.server;
        if (next->url == old.url && next->enabled == old.enabled) {
            return true;
        }
        // A test and its result belong to the server they ran against, so a change of address or of the switch ends them.
        stopTest();
        testLine_.Visibility(xaml::Visibility::Collapsed);
        // The host erases the token of the old address when the address changed (tokenToErase).
        host_->sensorServerChanged(old, *next);
        if (next->url != old.url) {
            tokenKey_.clear();
            updateTokenPlaceholder(*next);
        }
        telaviva::SensorSettings sensors = base;
        sensors.server = *next;
        submitSensors(sensors);
        return true;
    }

    // Saves the typed token under the saved address. The box is cleared only once the token is saved: Home Assistant shows a
    // long-lived token once, so a token that could not be saved stays in the box for another try.
    void SensorsPage::onTokenCommit()
    {
        if (!host_ || rebuilding_) {
            return;
        }
        const std::string token = winrt::to_string(tokenBox_.Password());
        if (token.empty()) {
            return;
        }
        const std::string url = host_->latestSnapshot().settings.sensors.server.url;
        if (url.empty()) {
            showNotice("sensors.needAddress");
            return;
        }
        if (host_->saveSensorToken(url, token)) {
            tokenBox_.Password(winrt::hstring{});
            clearNotice();
            tokenKey_ = url;
            showTokenStatus(telaviva::SensorTokenStatus::Present);
        } else {
            // The store kept the old entry, if there was one, so the placeholder and the warning stay as they were.
            showNotice("sensors.token.saveFailed");
        }
    }

    // Disables the server, clears its address, and deletes the token stored for it.
    void SensorsPage::onRemoveServer()
    {
        if (!host_) {
            return;
        }
        telaviva::SensorSettings sensors = host_->latestSnapshot().settings.sensors;
        const telaviva::SensorServerSettings previous = sensors.server;
        sensors.server.enabled = false;
        sensors.server.url.clear();
        // Clearing the address is a change of address, so the host erases the token of the old one.
        host_->sensorServerChanged(previous, sensors.server);
        submitSensors(sensors);

        stopTest();
        testLine_.Visibility(xaml::Visibility::Collapsed);
        addSensorButton_.IsEnabled(false);
        setSwitchQuietly(suppress_, enabledSwitch_, false);
        addressBox_.Text(winrt::hstring{});
        insecureBar_.IsOpen(false);
        tokenBox_.Password(winrt::hstring{});
        tokenKey_.clear();
        showTokenStatus(telaviva::SensorTokenStatus::Absent);
        clearNotice();
    }

    // The connection test uses the typed token, or the saved one when none is typed.
    void SensorsPage::startTest()
    {
        if (!host_ || testing_) {
            return;
        }
        const telaviva::SensorSettings base = host_->latestSnapshot().settings.sensors;
        const std::optional<telaviva::SensorServerSettings> server = readServerFields(base.server);
        if (!server || !server->enabled || server->url.empty()) {
            return;
        }
        testing_ = true;
        testTicks_ = 0;
        testButton_.IsEnabled(false);
        addSensorButton_.IsEnabled(false);
        telaviva::host::UpdateStatusLine(testLine_, StatusKind::Neutral, loc("sensors.test.testing"));
        testLine_.Visibility(xaml::Visibility::Visible);
        setTestBusy(true);
        host_->startSensorBrowse(server->url, winrt::to_string(tokenBox_.Password()));

        if (!testTimer_) {
            testTimer_ = DispatcherQueue().CreateTimer();
            testTimer_.Interval(winrt::Windows::Foundation::TimeSpan{ kTestIntervalTicks });
            testTimer_.Tick([this](auto const&, auto const&) { onTestTick(); });
        }
        testTimer_.Start();
        onTestTick();
    }

    void SensorsPage::onTestTick()
    {
        if (!testing_ || !host_) {
            return;
        }
        if (++testTicks_ > kTestTimeoutTicks) {
            finishTest(false, "sensors.error.unreachable");
            return;
        }
        // The host delivers the result on the UI thread; the alive flag covers a page that is already gone.
        const std::shared_ptr<std::atomic<bool>> alive = alive_;
        host_->listSensorEntities([this, alive](const telaviva::HaBrowseSnapshot& result) {
            if (alive->load()) {
                onTestResult(result);
            }
        });
    }

    void SensorsPage::onTestResult(const telaviva::HaBrowseSnapshot& result)
    {
        if (!testing_) {
            return;
        }
        if (result.state == telaviva::HaConnection::Connected) {
            finishTest(true, {});
            return;
        }
        if (result.error) {
            const std::string_view key = telaviva::host::connectionErrorKey(*result.error);
            if (!key.empty()) {
                finishTest(false, key);
            }
        }
    }

    void SensorsPage::finishTest(bool succeeded, std::string_view errorKey)
    {
        stopTest();
        if (succeeded) {
            telaviva::host::UpdateStatusLine(testLine_, StatusKind::Ok, loc("sensors.test.success"));
        } else {
            telaviva::host::UpdateStatusLine(testLine_, StatusKind::Error, loc(errorKey));
        }
        testLine_.Visibility(xaml::Visibility::Visible);
    }

    // The status dot gives way to a spinner while a test runs, as on the About page.
    void SensorsPage::setTestBusy(bool busy)
    {
        for (auto const& child : testLine_.as<xc::Panel>().Children()) {
            if (auto dot = child.try_as<xaml::Shapes::Ellipse>()) {
                dot.Visibility(busy ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);
            }
        }
        testRing_.IsActive(busy);
        testRing_.Visibility(busy ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
    }

    void SensorsPage::stopTest()
    {
        if (!testing_) {
            return;
        }
        testing_ = false;
        setTestBusy(false);
        if (testTimer_) {
            testTimer_.Stop();
        }
        // Every end of a test comes through here, so the Add sensor button is enabled again whatever ended it.
        addSensorButton_.IsEnabled(host_ != nullptr && host_->latestSnapshot().settings.sensors.server.enabled);
        if (host_) {
            host_->stopSensorBrowse();
        }
    }

    void SensorsPage::showNotice(std::string_view key)
    {
        noticeBar_.Message(loc(key));
        noticeBar_.IsOpen(true);
    }

    void SensorsPage::clearNotice()
    {
        noticeBar_.IsOpen(false);
    }

    void SensorsPage::submitSensors(const telaviva::SensorSettings& sensors)
    {
        if (host_) {
            host_->submit(telaviva::buildSensorsPayload(sensors));
        }
    }

    void SensorsPage::onRename(const std::string& id)
    {
        if (!host_) {
            return;
        }
        const telaviva::SensorSettings current = host_->latestSnapshot().settings.sensors;
        const telaviva::SensorItem* item = findItem(current, id);
        if (!item) {
            return;
        }
        xc::TextBox box;
        box.Text(utf8(item->name));
        xaml::Automation::AutomationProperties::SetName(box, loc("sensors.add.name"));

        xc::ContentDialog dialog;
        dialog.Title(winrt::box_value(loc("sensors.rename")));
        dialog.Content(box);
        dialog.PrimaryButtonText(loc("sensors.rename"));
        dialog.CloseButtonText(loc("sensors.cancel"));
        dialog.DefaultButton(xc::ContentDialogButton::Primary);
        dialog.PrimaryButtonClick([this, id, box](xc::ContentDialog const&, xc::ContentDialogButtonClickEventArgs const& args) {
            const std::optional<std::string> name = telaviva::normalizeSensorName(winrt::to_string(box.Text()));
            if (!host_ || !name) {
                args.Cancel(true);
                return;
            }
            telaviva::SensorSettings sensors = host_->latestSnapshot().settings.sensors;
            if (!telaviva::renameSensor(sensors, id, *name)) {
                args.Cancel(true);
                return;
            }
            submitSensors(sensors);
        });
        dialog.XamlRoot(XamlRoot());
        dialog.ShowAsync();
    }

    // A sensor that nothing uses is removed at once. One that automatic brightness or presence uses is confirmed first,
    // and the dialog names what stops.
    void SensorsPage::onRemove(const std::string& id)
    {
        if (!host_) {
            return;
        }
        const telaviva::Snapshot snapshot = host_->latestSnapshot();
        const telaviva::SensorSettings& current = snapshot.settings.sensors;
        const telaviva::SensorItem* item = findItem(current, id);
        if (!item) {
            return;
        }
        const telaviva::SensorUsage usage = telaviva::sensorUsage(current, id);
        if (usage.monitorIds.empty() && !usage.presence) {
            telaviva::SensorSettings sensors = current;
            telaviva::removeSensor(sensors, id);
            submitSensors(sensors);
            return;
        }

        std::wstring body;
        if (!usage.monitorIds.empty()) {
            std::string names;
            for (const std::string& monitorId : usage.monitorIds) {
                std::string name = monitorId;
                for (const telaviva::MonitorSnapshot& monitor : snapshot.monitors) {
                    if (monitor.id == monitorId && !monitor.name.empty()) {
                        name = monitor.name;
                    }
                }
                if (!names.empty()) {
                    names += ", ";
                }
                names += name;
            }
            body = telaviva::host::fillPlaceholder(telaviva::host::Str("sensors.remove.confirm.brightness"), L"{0}", wide(utf8(names)));
        }
        if (usage.presence) {
            if (!body.empty()) {
                body += L"\n";
            }
            body += telaviva::host::Str("sensors.remove.confirm.presence");
        }

        xc::TextBlock text;
        text.Text(winrt::hstring{ body });
        text.TextWrapping(xaml::TextWrapping::Wrap);

        xc::ContentDialog dialog;
        dialog.Title(winrt::box_value(winrt::hstring{
            telaviva::host::fillPlaceholder(telaviva::host::Str("sensors.remove.confirm.title"), L"{0}", wide(utf8(item->name))) }));
        dialog.Content(text);
        dialog.PrimaryButtonText(loc("sensors.remove.button"));
        dialog.CloseButtonText(loc("sensors.cancel"));
        dialog.DefaultButton(xc::ContentDialogButton::Close);
        dialog.PrimaryButtonClick([this, id](xc::ContentDialog const&, xc::ContentDialogButtonClickEventArgs const&) {
            if (!host_) {
                return;
            }
            telaviva::SensorSettings sensors = host_->latestSnapshot().settings.sensors;
            telaviva::removeSensor(sensors, id);
            submitSensors(sensors);
        });
        dialog.XamlRoot(XamlRoot());
        dialog.ShowAsync();
    }

    void SensorsPage::onAddSensor()
    {
        if (!host_) {
            return;
        }
        auto dialog = winrt::make<winrt::TelaViva::implementation::AddSensorDialog>();
        winrt::get_self<winrt::TelaViva::implementation::AddSensorDialog>(dialog)->Start(host_);
        dialog.XamlRoot(XamlRoot());
        dialog.ShowAsync();
    }
}
