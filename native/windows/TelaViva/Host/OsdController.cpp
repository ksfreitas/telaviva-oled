#include "pch.h"
#include "Host/OsdController.h"
#include "Host/Strings.h"

#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>
#include <winrt/Windows.Foundation.h>

#include <shellscalingapi.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <utility>

namespace telaviva::host {

namespace {

namespace peers = winrt::Microsoft::UI::Xaml::Automation::Peers;

// 100 ns ticks per millisecond, as TimeSpan counts them.
constexpr std::int64_t kTicksPerMillisecond = 10'000;

// Monitor names and values are UTF-8 in the model; the XAML text and the announcement are UTF-16.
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

}  // namespace

OsdController::OsdController(winrt::Microsoft::UI::Dispatching::DispatcherQueue const& dispatcher, std::shared_ptr<telaviva::MonitorHandles> handles)
    : dispatcher_{ dispatcher }, handles_{ std::move(handles) }
{
    model_ = std::make_unique<telaviva::OsdModel>(makeSchedule(dispatcher_));

    // The model reports every change here, on the UI thread. The window is touched only from these callbacks.
    model_->onShow = [this](telaviva::OsdContent const& content) {
        visible_.store(true);
        present(content);
    };
    model_->onUpdate = [this](telaviva::OsdContent const& content) {
        // A show for another monitor while visible moves the window; a value change only updates the text.
        if (content.monitorId != placedMonitorId_) {
            present(content);
        } else {
            applyContent(content);
        }
    };
    model_->onAnnounce = [this](telaviva::OsdContent const& content) {
        announce(content);
    };
    model_->onHide = [this] {
        visible_.store(false);
        if (window_) {
            // Fades out, then hides. A show during the fade cancels the hide.
            window_->hide(nullptr);
        }
    };
}

OsdController::~OsdController()
{
    // Queued lambdas check this flag first, so none of them touches this object after it starts to go.
    alive_->store(false);
    // The model goes first, so its timers are stopped before the window is destroyed.
    model_.reset();
    window_.reset();
}

void OsdController::show(telaviva::OsdContent content)
{
    // Marshalled because the model and the window belong to the UI thread.
    static_cast<void>(dispatcher_.TryEnqueue([this, alive = alive_, content = std::move(content)] {
        if (!alive->load()) {
            return;
        }
        model_->show(content);
    }));
}

void OsdController::update(std::string const& monitorId, double value)
{
    // Returns at once while hidden, so nothing is queued when the indicator is not shown.
    if (!visible_.load()) {
        return;
    }
    static_cast<void>(dispatcher_.TryEnqueue([this, alive = alive_, monitorId, value] {
        if (!alive->load()) {
            return;
        }
        if (!model_->visible() || model_->content().monitorId != monitorId) {
            return;
        }
        model_->update(value);
    }));
}

bool OsdController::visible() const
{
    return visible_.load();
}

telaviva::OsdSchedule OsdController::makeSchedule(winrt::Microsoft::UI::Dispatching::DispatcherQueue const& dispatcher)
{
    // Each arm creates a one-shot DispatcherQueueTimer, and its cancel stops that timer. The model
    // cancels both of its timers when it hides, so no timer exists while the indicator is hidden.
    return [dispatcher](std::chrono::milliseconds delay, std::function<void()> fire) -> telaviva::OsdCancel {
        winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer timer = dispatcher.CreateTimer();
        timer.Interval(winrt::Windows::Foundation::TimeSpan{ delay.count() * kTicksPerMillisecond });
        timer.IsRepeating(false);
        timer.Tick([fire = std::move(fire)](winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer const& sender, winrt::Windows::Foundation::IInspectable const&) {
            sender.Stop();
            fire();
        });
        timer.Start();
        return [timer] { timer.Stop(); };
    };
}

void OsdController::present(telaviva::OsdContent const& content)
{
    if (!window_) {
        window_ = std::make_unique<OsdWindow>();
    }
    applyContent(content);
    placedMonitorId_ = content.monitorId;

    const HMONITOR monitor = monitorFor(content.monitorId);
    MONITORINFO info{ sizeof(info) };
    if (!GetMonitorInfoW(monitor, &info)) {
        // monitorFor checked the handle a moment ago. A display change in between leaves the window hidden.
        return;
    }

    // The effective DPI of the monitor the window goes on. It falls back to USER_DEFAULT_SCREEN_DPI when the DPI cannot be read.
    UINT dpiX = USER_DEFAULT_SCREEN_DPI;
    UINT dpiY = USER_DEFAULT_SCREEN_DPI;
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpiX, &dpiY)) || dpiX == 0) {
        dpiX = USER_DEFAULT_SCREEN_DPI;
    }

    // The work area excludes the taskbar, so the placement leaves room for it.
    const telaviva::OsdRect workArea{ info.rcWork.left, info.rcWork.top, info.rcWork.right, info.rcWork.bottom };
    telaviva::OsdSizeDip size;
    size.width = telaviva::kOsdWidthDip;
    size.height = window_->measuredHeightDip();
    window_->showAt(telaviva::osdPlace(workArea, dpiX, size));
}

void OsdController::applyContent(telaviva::OsdContent const& content)
{
    const std::wstring name = utf8ToWide(content.monitorName);
    const std::wstring caption = telaviva::osdFillPlaceholders(Str("osd.caption"), name, Str("osd.label.volume"));
    const std::wstring valueText = utf8ToWide(telaviva::osdValueText(content.value));
    window_->apply(caption, valueText, telaviva::osdSliderFraction(content.value), content.muted());
}

void OsdController::announce(telaviva::OsdContent const& content)
{
    if (!window_) {
        return;
    }
    const std::wstring name = utf8ToWide(content.monitorName);
    const std::wstring valueText = utf8ToWide(telaviva::osdValueText(content.value));
    // osdAnnounceKey picks the muted or the volume text, the same rule the indicator uses.
    const std::wstring text = telaviva::osdFillPlaceholders(Str(telaviva::osdAnnounceKey(content)), name, valueText);

    // The caption's peer carries the notification. Focus does not move.
    const auto element = window_->captionElement();
    peers::AutomationPeer peer = peers::FrameworkElementAutomationPeer::FromElement(element);
    if (!peer) {
        peer = peers::FrameworkElementAutomationPeer::CreatePeerForElement(element);
    }
    if (!peer) {
        return;
    }
    peer.RaiseNotificationEvent(
        peers::AutomationNotificationKind::ActionCompleted,
        peers::AutomationNotificationProcessing::ImportantMostRecent,
        winrt::hstring{ text },
        winrt::hstring{ L"osd" });
}

HMONITOR OsdController::monitorFor(std::string const& monitorId) const
{
    // The primary monitor is the fallback for an unknown id, a zero handle or a stale handle.
    const auto primary = reinterpret_cast<telaviva::MonitorHandles::Handle>(
        MonitorFromPoint(POINT{ 0, 0 }, MONITOR_DEFAULTTOPRIMARY));
    const auto isValid = [](telaviva::MonitorHandles::Handle handle) {
        MONITORINFO info{ sizeof(info) };
        return GetMonitorInfoW(reinterpret_cast<HMONITOR>(handle), &info) != FALSE;
    };
    return reinterpret_cast<HMONITOR>(handles_->resolve(monitorId, isValid, primary));
}

}  // namespace telaviva::host
