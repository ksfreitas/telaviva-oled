// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "SensorsPage.xaml.h"
#include "AddSensorDialog.xaml.h"
#include "Host/SensorPageSupport.h"
#include "Host/SettingRow.h"
#include "Host/SettingsPageSupport.h"
#include "Host/Strings.h"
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

// The port from its text: digits only, and 1 to 65535.
std::optional<int> parsePort(const std::string& text)
{
    if (text.empty() || text.size() > 5 ||
        !std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isdigit(c) != 0; })) {
        return std::nullopt;
    }
    const int value = std::stoi(text);
    if (!telaviva::isValidMqttPort(value)) {
        return std::nullopt;
    }
    return value;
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
        passwordKey_.clear();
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

        // The text fields commit when they lose focus or when Enter is pressed.
        addressBox_ = xc::TextBox{};
        addressBox_.Width(260);
        addressBox_.Text(utf8(server.host));
        xaml::Automation::AutomationProperties::SetName(addressBox_, loc("sensors.address"));
        addressBox_.LostFocus([this](auto const&, auto const&) { commitServer(); });
        addressBox_.KeyDown([this](auto const&, xaml::Input::KeyRoutedEventArgs const& args) {
            if (args.Key() == winrt::Windows::System::VirtualKey::Enter) {
                commitServer();
            }
        });
        serverRows.push_back(telaviva::host::MakeChildRow(loc("sensors.address"), winrt::hstring{}, addressBox_));

        portBox_ = xc::TextBox{};
        portBox_.Width(120);
        portBox_.Text(utf8(std::to_string(server.port)));
        xaml::Automation::AutomationProperties::SetName(portBox_, loc("sensors.port"));
        portBox_.LostFocus([this](auto const&, auto const&) { commitServer(); });
        portBox_.KeyDown([this](auto const&, xaml::Input::KeyRoutedEventArgs const& args) {
            if (args.Key() == winrt::Windows::System::VirtualKey::Enter) {
                commitServer();
            }
        });
        serverRows.push_back(telaviva::host::MakeChildRow(loc("sensors.port"), winrt::hstring{}, portBox_));

        userBox_ = xc::TextBox{};
        userBox_.Width(260);
        userBox_.Text(utf8(server.username));
        xaml::Automation::AutomationProperties::SetName(userBox_, loc("sensors.user"));
        userBox_.LostFocus([this](auto const&, auto const&) { commitServer(); });
        userBox_.KeyDown([this](auto const&, xaml::Input::KeyRoutedEventArgs const& args) {
            if (args.Key() == winrt::Windows::System::VirtualKey::Enter) {
                commitServer();
            }
        });
        serverRows.push_back(telaviva::host::MakeChildRow(loc("sensors.user"), winrt::hstring{}, userBox_));

        // The stored password is never shown: the box stays empty, and its placeholder says that one is saved.
        passwordBox_ = xc::PasswordBox{};
        passwordBox_.Width(260);
        xaml::Automation::AutomationProperties::SetName(passwordBox_, loc("sensors.password.label"));
        passwordBox_.LostFocus([this](auto const&, auto const&) { onPasswordCommit(); });
        passwordBox_.KeyDown([this](auto const&, xaml::Input::KeyRoutedEventArgs const& args) {
            if (args.Key() == winrt::Windows::System::VirtualKey::Enter) {
                onPasswordCommit();
            }
        });
        // Shown under the box while the saved password cannot be read. It stays hidden until the page reads the store.
        passwordLine_ = telaviva::host::MakeStatusLine(StatusKind::Warning, loc("sensors.password.unreadable"), true);
        passwordLine_.Visibility(xaml::Visibility::Collapsed);
        serverRows.push_back(
            telaviva::host::MakeChildRow(loc("sensors.password.label"), winrt::hstring{}, passwordBox_, passwordLine_));

        tlsSwitch_ = makeSwitch(server.tls, loc("sensors.tls.toggle"));
        tlsSwitch_.Toggled([this](auto const&, auto const&) {
            tlsNoticeBar_.IsOpen(!tlsSwitch_.IsOn());
            if (!suppress_ && !rebuilding_) {
                commitServer();
            }
        });
        serverRows.push_back(telaviva::host::MakeChildRow(loc("sensors.tls.toggle"), winrt::hstring{}, tlsSwitch_));
        tlsNoticeBar_ = xc::InfoBar{};
        tlsNoticeBar_.Severity(xc::InfoBarSeverity::Warning);
        tlsNoticeBar_.IsClosable(false);
        tlsNoticeBar_.Message(loc("sensors.tls.notice"));
        tlsNoticeBar_.IsOpen(!server.tls);

        testButton_ = xc::Button{};
        testButton_.Content(winrt::box_value(loc("sensors.test.button")));
        testButton_.Click([this](auto const&, auto const&) { startTest(); });
        testLine_ = telaviva::host::MakeStatusLine(StatusKind::Neutral, winrt::hstring{}, true);
        testLine_.Visibility(xaml::Visibility::Collapsed);
        serverRows.push_back(telaviva::host::MakeChildRow(loc("sensors.test.button"), winrt::hstring{}, testButton_, testLine_));

        removeServerButton_ = xc::Button{};
        removeServerButton_.Content(winrt::box_value(loc("sensors.server.remove")));
        removeServerButton_.Click([this](auto const&, auto const&) { onRemoveServer(); });
        serverRows.push_back(telaviva::host::MakeChildRow(loc("sensors.server.remove"), winrt::hstring{}, removeServerButton_));
        RowsPanel().Children().Append(telaviva::host::MakeSettingGroup(serverCard, serverRows));

        // The TLS notice and the connection state follow the card.
        RowsPanel().Children().Append(tlsNoticeBar_);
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

    // Copies the connection state and the switches that follow the settings. The text fields are left as the user typed them.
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

        const bool connected = server.enabled && state.connection == telaviva::MqttConnection::Connected;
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

        const bool hostValid = !server.host.empty() && telaviva::isValidMqttHost(server.host);
        // The Add sensor dialog shares the browse session with the connection test, so it waits for the test to end.
        addSensorButton_.IsEnabled(server.enabled && !testing_);
        testButton_.IsEnabled(server.enabled && hostValid && !testing_);
        updatePasswordPlaceholder(server);
    }

    void SensorsPage::updatePasswordPlaceholder(const telaviva::SensorServerSettings& server)
    {
        if (!host_) {
            return;
        }
        const std::string key = server.host + ":" + std::to_string(server.port);
        if (key == passwordKey_) {
            return;
        }
        passwordKey_ = key;
        showPasswordStatus(server.host.empty() ? telaviva::SensorPasswordStatus::Absent
                                               : host_->sensorPasswordStatus(server.host, server.port));
    }

    void SensorsPage::showPasswordStatus(telaviva::SensorPasswordStatus status)
    {
        passwordBox_.PlaceholderText(
            status == telaviva::SensorPasswordStatus::Present ? loc("sensors.password.saved") : winrt::hstring{});
        passwordLine_.Visibility(
            status == telaviva::SensorPasswordStatus::Unreadable ? xaml::Visibility::Visible : xaml::Visibility::Collapsed);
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
                statusKindFor(value.status), winrt::hstring{ telaviva::host::sensorValueText(value, item.kind) }, true);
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
                winrt::hstring{ telaviva::host::sensorValueText(value, items[i].kind) });
            sensorRows_[i].receivedText.Text(winrt::hstring{ telaviva::host::receivedText(value, now) });
        }
    }

    // Reads the server fields and checks them. A field that is not valid is put back, and the reason is shown.
    std::optional<telaviva::SensorServerSettings> SensorsPage::readServerFields(const telaviva::SensorServerSettings& base)
    {
        telaviva::SensorServerSettings next = base;
        next.enabled = enabledSwitch_.IsOn();
        next.tls = tlsSwitch_.IsOn();
        next.host = trimmed(winrt::to_string(addressBox_.Text()));
        next.username = winrt::to_string(userBox_.Text());

        const std::optional<int> port = parsePort(trimmed(winrt::to_string(portBox_.Text())));
        if (!port) {
            showNotice("sensors.invalid.port");
            portBox_.Text(utf8(std::to_string(base.port)));
            return std::nullopt;
        }
        next.port = static_cast<std::uint16_t>(*port);

        if (next.host.empty()) {
            if (next.enabled) {
                showNotice("sensors.needAddress");
                addressBox_.Text(utf8(base.host));
                setSwitchQuietly(suppress_, enabledSwitch_, false);
                return std::nullopt;
            }
        } else if (!telaviva::isValidMqttHost(next.host)) {
            showNotice("sensors.invalid.address");
            addressBox_.Text(utf8(base.host));
            return std::nullopt;
        }
        if (!telaviva::isValidMqttUsername(next.username)) {
            userBox_.Text(utf8(base.username));
            return std::nullopt;
        }
        clearNotice();
        return next;
    }

    // Submits the server fields in one settings update. A changed address or port takes the password of the old one with it.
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
        if (next->host == old.host && next->port == old.port && next->username == old.username &&
            next->tls == old.tls && next->enabled == old.enabled) {
            return true;
        }
        // The host erases the password of the old address and port when the rule says so (passwordKeysToErase).
        host_->sensorServerChanged(old, *next);
        if (next->host != old.host || next->port != old.port) {
            passwordKey_.clear();
            updatePasswordPlaceholder(*next);
        }
        telaviva::SensorSettings sensors = base;
        sensors.server = *next;
        submitSensors(sensors);
        return true;
    }

    void SensorsPage::onPasswordCommit()
    {
        if (!host_ || rebuilding_) {
            return;
        }
        const std::string password = winrt::to_string(passwordBox_.Password());
        if (password.empty()) {
            return;
        }
        const std::string host = trimmed(winrt::to_string(addressBox_.Text()));
        const std::optional<int> port = parsePort(trimmed(winrt::to_string(portBox_.Text())));
        // The box is cleared at once: the password is never shown again, whether it was saved or not.
        passwordBox_.Password(winrt::hstring{});
        if (host.empty()) {
            showNotice("sensors.needAddress");
            return;
        }
        if (!telaviva::isValidMqttHost(host)) {
            showNotice("sensors.invalid.address");
            return;
        }
        if (!port) {
            showNotice("sensors.invalid.port");
            return;
        }
        if (host_->saveSensorPassword(host, static_cast<std::uint16_t>(*port), password)) {
            clearNotice();
            passwordKey_ = host + ":" + std::to_string(*port);
            showPasswordStatus(telaviva::SensorPasswordStatus::Present);
        } else {
            // The store kept the old entry, if there was one, so the placeholder and the warning stay as they were.
            showNotice("sensors.password.saveFailed");
        }
    }

    // Disables the server and clears its address and user name, and deletes the password stored for it.
    void SensorsPage::onRemoveServer()
    {
        if (!host_) {
            return;
        }
        telaviva::SensorSettings sensors = host_->latestSnapshot().settings.sensors;
        const telaviva::SensorServerSettings previous = sensors.server;
        sensors.server.enabled = false;
        sensors.server.host.clear();
        sensors.server.username.clear();
        // Clearing the address is a change of address, so the host erases the password of the old one when the rule says so.
        host_->sensorServerChanged(previous, sensors.server);
        submitSensors(sensors);

        stopTest();
        addSensorButton_.IsEnabled(false);
        setSwitchQuietly(suppress_, enabledSwitch_, false);
        addressBox_.Text(winrt::hstring{});
        userBox_.Text(winrt::hstring{});
        passwordBox_.Password(winrt::hstring{});
        passwordKey_.clear();
        showPasswordStatus(telaviva::SensorPasswordStatus::Absent);
        clearNotice();
    }

    void SensorsPage::startTest()
    {
        if (!host_ || testing_) {
            return;
        }
        const telaviva::SensorSettings base = host_->latestSnapshot().settings.sensors;
        const std::optional<telaviva::SensorServerSettings> server = readServerFields(base.server);
        if (!server || !server->enabled || server->host.empty()) {
            return;
        }
        testing_ = true;
        testTicks_ = 0;
        testButton_.IsEnabled(false);
        addSensorButton_.IsEnabled(false);
        telaviva::host::UpdateStatusLine(testLine_, StatusKind::Neutral, loc("sensors.test.testing"));
        testLine_.Visibility(xaml::Visibility::Visible);
        host_->startSensorBrowse(*server);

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
        host_->listSensorTopics([this, alive](const telaviva::MqttBrowseSnapshot& result) {
            if (alive->load()) {
                onTestResult(result);
            }
        });
    }

    void SensorsPage::onTestResult(const telaviva::MqttBrowseSnapshot& result)
    {
        if (!testing_) {
            return;
        }
        if (result.state == telaviva::MqttConnection::Connected) {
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

    void SensorsPage::stopTest()
    {
        if (!testing_) {
            return;
        }
        testing_ = false;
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
