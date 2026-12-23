// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "AdvancedPage.xaml.h"
#include "Host/SettingRow.h"
#include "Host/SettingsPageSupport.h"
#include "Host/Strings.h"
#include "Platform/CameraSelection.h"
#include "Platform/CameraStatusText.h"
#include "Platform/DeviceSelection.h"
#include "Platform/FaceConfidence.h"
#include "Platform/SettingsModel.h"

#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.System.Threading.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cwctype>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if __has_include("AdvancedPage.g.cpp")
#include "AdvancedPage.g.cpp"
#endif

namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;
namespace xc = winrt::Microsoft::UI::Xaml::Controls;

// One second in 100 ns ticks, the unit of TimeSpan.
constexpr std::int64_t kOneSecondTicks = 10'000'000;

using telaviva::host::loc;
using telaviva::host::utf8;

// "<adapter> (integrated GPU)" or "<adapter> (discrete GPU)".
winrt::hstring withKind(std::string_view description, std::string_view kindKey)
{
    return winrt::hstring{ std::wstring{ utf8(description).c_str() } + L" (" + loc(kindKey).c_str() + L")" };
}

// Picker text for one device: the labels are Str() keys, GPUs show their adapter name.
winrt::hstring optionLabel(const telaviva::DeviceOption& option)
{
    switch (option.kind) {
    case telaviva::DeviceKind::Auto:
        return loc("inference.auto");
    case telaviva::DeviceKind::Cpu:
        return loc("inference.cpu");
    case telaviva::DeviceKind::IntegratedGpu:
        return withKind(option.description, "inference.kind.integrated");
    case telaviva::DeviceKind::DiscreteGpu:
        return withKind(option.description, "inference.kind.discrete");
    case telaviva::DeviceKind::Gpu:
        break;
    }
    return utf8(option.description);
}

// Whole percent of a slider value, the unit the setting is stored in.
int percentOf(double value)
{
    return static_cast<int>(std::lround(value));
}

// The default button does nothing at the default value, so it is enabled only away from it.
void setDefaultEnabled(xc::Button const& button, int percent)
{
    button.IsEnabled(percent != telaviva::kFaceConfidenceDefaultPercent);
}

// "Last check: NN%", or the no-reading text until the core reports a face confidence.
winrt::hstring faceReadingText(std::optional<int> percent)
{
    if (!percent) {
        return loc("faceConfidence.noReading");
    }
    std::wstring text = telaviva::host::Str("faceConfidence.reading");
    const std::wstring placeholder = L"{0}";
    const std::size_t at = text.find(placeholder);
    if (at != std::wstring::npos) {
        text.replace(at, placeholder.size(), std::to_wstring(*percent));
    }
    return winrt::hstring{ text };
}

// Switch with empty On and Off text; the row header already names the setting.
xc::ToggleSwitch makeSwitch(winrt::hstring const& name)
{
    xc::ToggleSwitch toggle;
    toggle.OnContent(winrt::box_value(winrt::hstring{}));
    toggle.OffContent(winrt::box_value(winrt::hstring{}));
    xaml::Automation::AutomationProperties::SetName(toggle, name);
    return toggle;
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
    AdvancedPage::AdvancedPage()
    {
        InitializeComponent();
        // The host arrives after construction, so the lists are filled when the page is first shown.
        Loaded([this](auto const&, auto const&) {
            fillDeviceBox();
            reloadCameras();
            onPoll();
            startPolling();
        });
        Unloaded([this](auto const&, auto const&) {
            if (poll_) {
                poll_.Stop();
            }
        });
        RefreshStrings();
    }

    void AdvancedPage::SetHost(telaviva::host::ISettingsHost* host)
    {
        host_ = host;
        fillDeviceBox();
        syncAlwaysOn();
        syncFaceConfidence();
        updateReport(host_ ? host_->latestSnapshot() : telaviva::Snapshot{});
    }

    void AdvancedPage::RefreshStrings()
    {
        PageTitle().Text(loc("settings.tab.advanced"));

        // Rebuilt rather than edited in place, as on the General page. The lists are refilled below.
        RowsPanel().Children().Clear();
        const telaviva::Snapshot snapshot = host_ ? host_->latestSnapshot() : telaviva::Snapshot{};
        builtRevision_ = snapshot.revision;

        // Camera: the warning bar, the picker and the infrared switch, then the keep-alive switch and its warning.
        // Built here so it follows the same rebuild as the rows below.
        RowsPanel().Children().Append(telaviva::host::MakeSectionHeader(loc("camera"), true));

        // Camera problems: a warning bar just above the picker, filled by updateCameraStatus.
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

        // Camera: the picker with its status in the row, filled below from the latest snapshot.
        cameraBox_ = xc::ComboBox{};
        xaml::Automation::AutomationProperties::SetName(cameraBox_, loc("camera"));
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
        xc::ToggleSwitch infraredSwitch = telaviva::host::makeSwitch(snapshot.settings.infrared_presence, infraredHeader);
        infraredSwitch.Toggled([this](auto const& sender, auto const&) {
            const bool enabled = sender.as<xc::ToggleSwitch>().IsOn();
            edit([enabled](telaviva::SettingsDraft& draft) { draft.infraredPresence = enabled; });
        });
        // Infrared status line inside the row: a dot and the infrared state. updateInfrared sets its kind and text and hides it when there is none.
        infraredStatus_ = telaviva::host::MakeStatusLine(telaviva::host::StatusKind::Neutral, winrt::hstring{}, true);
        infraredRow_ = telaviva::host::MakeSettingRow(L"eye", infraredHeader, loc("infrared.help"), infraredSwitch, infraredStatus_);
        RowsPanel().Children().Append(infraredRow_);

        alwaysOnSwitch_ = makeSwitch(loc("alwaysOnCamera"));
        alwaysOnSwitch_.Toggled([this](auto const& sender, auto const&) {
            if (suppress_ || !host_) {
                return;
            }
            const bool enabled = sender.as<xc::ToggleSwitch>().IsOn();
            edit([enabled](telaviva::SettingsDraft& draft) { draft.alwaysOnCamera = enabled; });
        });
        // The explanation is an attached row, so it reads as the reason behind the switch.
        const auto alwaysOnRow = telaviva::host::MakeSettingRow(L"camera", loc("alwaysOnCamera"), loc("alwaysOnCameraHelp"), alwaysOnSwitch_);
        const auto warningRow = telaviva::host::MakeChildRow(loc("alwaysOnCameraWarningTitle"), loc("alwaysOnCameraWarning"), nullptr);
        RowsPanel().Children().Append(telaviva::host::MakeSettingGroup(alwaysOnRow, { warningRow }));

        // The slider submits only the moves the user makes: a value written from the stored setting is not submitted.
        const auto faceConfidence = telaviva::host::MakePercentSlider(telaviva::kFaceConfidenceMinPercent,
            telaviva::kFaceConfidenceMaxPercent, telaviva::kFaceConfidenceDefaultPercent,
            telaviva::kFaceConfidenceStepPercent, loc("faceConfidence.title"));
        faceConfidenceSlider_ = faceConfidence.slider;
        faceConfidenceSlider_.ValueChanged([this](auto const& sender, auto const&) {
            const int percent = percentOf(sender.as<xc::Slider>().Value());
            setDefaultEnabled(faceConfidenceDefault_, percent);
            if (suppress_ || !host_ || percent == faceConfidenceSynced_) {
                return;
            }
            faceConfidenceSynced_ = percent;
            edit([percent](telaviva::SettingsDraft& draft) { draft.faceConfidencePercent = static_cast<double>(percent); });
        });

        faceConfidenceDefault_ = xc::Button{};
        faceConfidenceDefault_.Content(winrt::box_value(loc("faceConfidence.useDefault")));
        faceConfidenceDefault_.Click([this](auto const&, auto const&) {
            faceConfidenceSlider_.Value(telaviva::kFaceConfidenceDefaultPercent);
        });
        setDefaultEnabled(faceConfidenceDefault_, percentOf(faceConfidenceSlider_.Value()));

        // updateReport sets this text each second from the latest snapshot.
        faceConfidenceReading_ = xc::TextBlock{};
        faceConfidenceReading_.TextWrapping(xaml::TextWrapping::Wrap);
        faceConfidenceReading_.Text(loc("faceConfidence.noReading"));

        const auto faceConfidenceRow = telaviva::host::MakeSettingRow(L"camera", loc("faceConfidence.title"),
            loc("faceConfidence.help"), faceConfidence.element);
        // Not MakeChildRow: that row dims its text while its control is disabled, which would dim the reading at the default.
        xc::StackPanel readingPanel;
        readingPanel.Spacing(4);
        readingPanel.Children().Append(faceConfidenceReading_);
        readingPanel.Children().Append(telaviva::host::MakeCaption(loc("faceConfidence.readingHelp")));
        const auto readingRow = telaviva::host::MakeSettingRow(L"", winrt::hstring{}, winrt::hstring{}, faceConfidenceDefault_, readingPanel);
        RowsPanel().Children().Append(telaviva::host::MakeSettingGroup(faceConfidenceRow, { readingRow }));

        RowsPanel().Children().Append(telaviva::host::MakeSectionHeader(loc("inference.title"), false));

        const winrt::hstring deviceHeader = loc("inference.title");
        deviceBox_ = xc::ComboBox{};
        xaml::Automation::AutomationProperties::SetName(deviceBox_, deviceHeader);
        deviceBox_.SelectionChanged([this](auto const& sender, auto const&) {
            if (suppress_ || !host_) {
                return;
            }
            const int index = sender.as<xc::ComboBox>().SelectedIndex();
            if (index < 0 || index >= static_cast<int>(deviceIds_.size())) {
                return;
            }
            const std::string id = deviceIds_[static_cast<std::size_t>(index)];
            edit([id](telaviva::SettingsDraft& draft) { draft.inferenceDevice = id; });
        });
        // The device in use sits at the right of its attached row; updateReport sets its kind and text.
        inUseLine_ = telaviva::host::MakeStatusLine(telaviva::host::StatusKind::Neutral, winrt::hstring{}, false);
        const auto deviceRow = telaviva::host::MakeSettingRow(L"chip", deviceHeader, loc("inference.help"), deviceBox_);
        const auto inUseRow = telaviva::host::MakeChildRow(loc("inference.inUseTitle"), loc("inference.discreteHelp"), inUseLine_);
        RowsPanel().Children().Append(telaviva::host::MakeSettingGroup(deviceRow, { inUseRow }));

        noticeBar_ = xc::InfoBar{};
        noticeBar_.Severity(xc::InfoBarSeverity::Warning);
        noticeBar_.IsClosable(false);
        noticeBar_.IsOpen(false);
        RowsPanel().Children().Append(noticeBar_);

        fillDeviceBox();
        syncAlwaysOn();
        syncFaceConfidence();
        // Fills the camera picker and its status from the same snapshot the poll reads from.
        cameras_ = pickerCameras(host_ ? host_->cameras() : std::vector<telaviva::CameraInfo>{});
        fillCameraBox(snapshot.settings.selected_camera_id);
        updateCameraStatus(snapshot);
        updateInfrared(snapshot);
        updateReport(snapshot);
    }

    void AdvancedPage::edit(const std::function<void(telaviva::SettingsDraft&)>& change)
    {
        telaviva::host::editSettings(host_, change);
    }

    void AdvancedPage::fillDeviceBox()
    {
        if (!deviceBox_ || !host_) {
            return;
        }
        const std::string stored = host_->currentSettings().inference_device;

        // suppress_ keeps the programmatic population and selection from submitting a change.
        suppress_ = true;
        deviceBox_.Items().Clear();
        deviceIds_.clear();
        bool listed = false;
        for (const auto& option : host_->inferenceDevices()) {
            deviceIds_.push_back(option.id);
            deviceBox_.Items().Append(winrt::box_value(optionLabel(option)));
            listed = listed || option.id == stored;
        }
        // A stored id that is not in the list (a GPU that is gone) stands for itself as one extra item.
        if (!listed) {
            deviceIds_.push_back(stored);
            deviceBox_.Items().Append(winrt::box_value(loc("inference.missing")));
        }
        const auto found = std::find(deviceIds_.begin(), deviceIds_.end(), stored);
        deviceBox_.SelectedIndex(static_cast<int>(found - deviceIds_.begin()));
        suppress_ = false;
    }

    void AdvancedPage::syncAlwaysOn()
    {
        if (!alwaysOnSwitch_ || !host_) {
            return;
        }
        // suppress_ keeps the programmatic toggle from submitting a change.
        suppress_ = true;
        alwaysOnSwitch_.IsOn(host_->currentSettings().always_on_camera);
        suppress_ = false;
    }

    void AdvancedPage::syncFaceConfidence()
    {
        if (!faceConfidenceSlider_ || !host_) {
            return;
        }
        // suppress_ keeps the programmatic move from submitting a change.
        suppress_ = true;
        faceConfidenceSlider_.Value(host_->currentSettings().face_confidence_percent);
        suppress_ = false;
        // Read back from the slider, which clamps the stored value into its range, so the synced value matches what is shown.
        const int percent = percentOf(faceConfidenceSlider_.Value());
        faceConfidenceSynced_ = percent;
        setDefaultEnabled(faceConfidenceDefault_, percent);
    }

    void AdvancedPage::startPolling()
    {
        if (!poll_) {
            poll_ = DispatcherQueue().CreateTimer();
            poll_.Interval(winrt::Windows::Foundation::TimeSpan{ kOneSecondTicks });
            poll_.Tick([this](auto const&, auto const&) { onPoll(); });
        }
        poll_.Start();
    }

    void AdvancedPage::onPoll()
    {
        if (!host_) {
            return;
        }
        // One snapshot per tick: the camera rows and the report below all read this copy.
        const telaviva::Snapshot snapshot = host_->latestSnapshot();
        if (builtRevision_ == 0 && snapshot.revision != 0) {
            // Built before the first snapshot arrived, so the camera picker holds placeholder values.
            RefreshStrings();
            return;
        }
        syncCameras(snapshot.settings.selected_camera_id);
        updateCameraStatus(snapshot);
        updateInfrared(snapshot);
        updateReport(snapshot);
    }

    void AdvancedPage::reloadCameras()
    {
        if (!host_) {
            return;
        }
        telaviva::host::ISettingsHost* host = host_;
        // Enumeration blocks on WinRT calls, so it runs on the thread pool; the poll reads the cache.
        winrt::Windows::System::Threading::ThreadPool::RunAsync([host](auto const&) { host->refreshCameras(); });
    }

    void AdvancedPage::syncCameras(const std::optional<std::string>& selected)
    {
        std::vector<telaviva::CameraInfo> found = pickerCameras(host_->cameras());
        if (sameCameras(found, cameras_)) {
            return;
        }
        cameras_ = std::move(found);
        fillCameraBox(selected);
    }

    void AdvancedPage::fillCameraBox(const std::optional<std::string>& selected)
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

    void AdvancedPage::updateCameraStatus(const telaviva::Snapshot& snapshot)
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

    void AdvancedPage::updateInfrared(const telaviva::Snapshot& snapshot)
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

    void AdvancedPage::updateReport(const telaviva::Snapshot& snapshot)
    {
        // The reading comes from the snapshot, not the device report, so it is set even when the device status line is not built.
        if (host_ && faceConfidenceReading_) {
            const auto percent = telaviva::faceReadingPercent(snapshot.camera.faceConfidence);
            faceConfidenceReading_.Text(faceReadingText(percent));
        }
        if (!host_ || !inUseLine_ || !noticeBar_) {
            return;
        }
        const telaviva::InferenceReport report = host_->inferenceReport();
        const auto key = telaviva::inferenceNoticeKey(report);

        // In use is positive; a chosen device that failed or was unavailable (a notice) warns; not decided is neutral.
        telaviva::host::StatusKind kind = telaviva::host::StatusKind::Neutral;
        winrt::hstring text = loc("inference.notDecided");
        if (report.decided) {
            kind = key ? telaviva::host::StatusKind::Warning : telaviva::host::StatusKind::Ok;
            text = utf8(report.activeLabel);
        }
        telaviva::host::UpdateStatusLine(inUseLine_, kind, text);

        if (key) {
            noticeBar_.Message(loc(*key));
            noticeBar_.IsOpen(true);
        }
        else {
            noticeBar_.IsOpen(false);
        }
    }
}
