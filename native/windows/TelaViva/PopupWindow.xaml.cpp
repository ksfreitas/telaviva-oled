// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "PopupWindow.xaml.h"
#include "MonitorCard.xaml.h"
#include "Host/LineIcon.h"
#include "Host/Strings.h"
#include "Host/SystemMotion.h"
#include "microsoft.ui.xaml.window.h"

#include <winrt/Microsoft.UI.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.ViewManagement.h>

#include <dwmapi.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <iterator>
#include <limits>
#include <string>
#include <utility>
#include <vector>

#if __has_include("PopupWindow.g.cpp")
#include "PopupWindow.g.cpp"
#endif

namespace winrt
{
    using namespace Microsoft::UI::Xaml;
}

namespace winrt::TelaViva::implementation
{
    namespace {
        // The DWM enums are referenced by value: the SDK headers gate them behind newer NTDDI versions.
        constexpr DWORD kDwmwaWindowCornerPreference = 33;
        constexpr DWORD kDwmwcpRound = 2;
        constexpr DWORD kDwmwaBorderColor = 34;
        constexpr DWORD kDwmwaColorNone = 0xFFFFFFFE;

        winrt::hstring localized(std::string_view key)
        {
            return winrt::hstring{ telaviva::host::Str(key) };
        }

        // Application resources resolve theme keys for the active theme, so the brush follows it.
        Microsoft::UI::Xaml::Media::Brush themeBrush(std::wstring_view key)
        {
            return Microsoft::UI::Xaml::Application::Current().Resources()
                .Lookup(winrt::box_value(winrt::hstring{ key })).as<Microsoft::UI::Xaml::Media::Brush>();
        }

        // Detected and low light use the styleguide colors, and so does an attention problem from the presence sensor
        // (the warning amber). The other states follow the theme.
        Microsoft::UI::Xaml::Media::Brush cameraDotBrush(telaviva::host::PresenceIcon presence, bool attention)
        {
            if (attention || presence == telaviva::host::PresenceIcon::LowLight) {
                return Microsoft::UI::Xaml::Media::SolidColorBrush{ winrt::Windows::UI::ColorHelper::FromArgb(0xFF, 0xF0, 0xB4, 0x29) };
            }
            if (presence == telaviva::host::PresenceIcon::Detected) {
                return Microsoft::UI::Xaml::Media::SolidColorBrush{ winrt::Windows::UI::ColorHelper::FromArgb(0xFF, 0x5E, 0xC8, 0xF2) };
            }
            return themeBrush(L"TextFillColorSecondaryBrush");
        }

        // The Windows flyout stroke is subtle; the bright default border was the S11 defect.
        bool isDarkTheme()
        {
            try {
                winrt::Windows::UI::ViewManagement::UISettings settings;
                const auto background = settings.GetColorValue(winrt::Windows::UI::ViewManagement::UIColorType::Background);
                const double luminance = 0.299 * background.R + 0.587 * background.G + 0.114 * background.B;
                return luminance < 128.0;
            }
            catch (const winrt::hresult_error&) {
                return true;
            }
        }

        // High contrast replaces the flyout's transparent backdrop and its frame color with system colors.
        bool isHighContrast()
        {
            try {
                return winrt::Windows::UI::ViewManagement::AccessibilitySettings{}.HighContrast();
            }
            catch (const winrt::hresult_error&) {
                return false;
            }
        }

        void applyBorderColor(HWND hwnd)
        {
            COLORREF color = isDarkTheme() ? RGB(61, 61, 61) : RGB(200, 200, 200);
            // DWM takes a COLORREF, not a theme resource, so high contrast uses the system frame color.
            if (isHighContrast()) {
                color = GetSysColor(COLOR_WINDOWFRAME);
            }
            // Fall back to no border when the attribute is rejected, rather than keep the bright default.
            if (FAILED(DwmSetWindowAttribute(hwnd, kDwmwaBorderColor, &color, sizeof(color)))) {
                DWORD none = kDwmwaColorNone;
                DwmSetWindowAttribute(hwnd, kDwmwaBorderColor, &none, sizeof(none));
            }
        }

        // Pre-Windows 11 builds ignore these attributes, so the failures are not actionable.
        void applyFrameAttributes(HWND hwnd)
        {
            DWORD corner = kDwmwcpRound;
            DwmSetWindowAttribute(hwnd, kDwmwaWindowCornerPreference, &corner, sizeof(corner));
            applyBorderColor(hwnd);
        }

        // Width and the height cap only; header, cards, notice and footer are measured in Relayout.
        telaviva::PopupMetrics flyoutMetrics()
        {
            return telaviva::PopupMetrics{};
        }

        // Keep in step with the RootGrid Padding in PopupWindow.xaml.
        constexpr double kRootPadding = 0;
        // Keep in step with the CardsPanel side margin in PopupWindow.xaml.
        constexpr double kCardSideMargin = 12;
        // Slack added to each measured card height: at fractional scales (125%, 150%) the laid-out card is up to ~3 DIP taller than its measured desired height, which clipped the bottom of the card in the scroll viewport.
        constexpr double kCardMeasureSlack = 4.0;

        // One step per frame at 60 Hz.
        constexpr std::chrono::milliseconds kFadeStep{ 16 };

        // Monotonic milliseconds for the fade: late timer ticks skip steps and do not make it longer.
        std::int64_t fadeClockMs()
        {
            return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
        }
    }

    PopupWindow::PopupWindow()
    {
        InitializeComponent();

        // Line icons fill the buttons and Border hosts declared in the XAML; the markup itself carries no icon glyphs.
        RefreshButton().Content(telaviva::host::MakeLineIcon(L"refresh", 16, 1.5));
        QuitButton().Content(telaviva::host::MakeLineIcon(L"power", 16, 1.5));
        NoticeIcon().Child(telaviva::host::MakeLineIcon(L"warning", 16, 1.5));
        CameraBannerIcon().Child(telaviva::host::MakeLineIcon(L"warning", 16, 1.5));
        SettingsIcon().Child(telaviva::host::MakeLineIcon(L"gear", 16, 1.4));

        // Unpackaged WinUI gives the window its HWND only through IWindowNative.
        Window window = *this;
        window.as<::IWindowNative>()->get_WindowHandle(&hwnd_);

        auto appWindow = AppWindow();

        // The context-menu presenter is the flyout presenter: it owns the window style, so the
        // frame is configured through it rather than by editing the HWND style directly.
        auto presenter = Microsoft::UI::Windowing::OverlappedPresenter::CreateForContextMenu();
        presenter.IsAlwaysOnTop(true);
        appWindow.SetPresenter(presenter);

        // IsShownInSwitchers exists in this Windows App SDK (AppWindow), so the tool-window style is not needed.
        appWindow.IsShownInSwitchers(false);

        // Acrylic is replaced by the system page brush in high contrast, where transparency hurts legibility.
        if (isHighContrast()) {
            SystemBackdrop(nullptr);
            // try_as: a missing resource leaves the default background rather than throwing at construction.
            if (auto brush = Microsoft::UI::Xaml::Application::Current().Resources()
                .Lookup(winrt::box_value(winrt::hstring{ L"ApplicationPageBackgroundThemeBrush" }))
                .try_as<Microsoft::UI::Xaml::Media::Brush>()) {
                RootGrid().Background(brush);
            }
        }
        else {
            SystemBackdrop(Microsoft::UI::Xaml::Media::DesktopAcrylicBackdrop{});
        }

        // Static strings are set here because the XAML carries no literal text (ADR 0015).
        EmptyText().Text(localized("noDisplays"));
        EmptyCaptionText().Text(localized("ddcUnavailable"));
        NoticeText().Text(localized("flyout.coreunavailable"));
        AppTitleText().Text(localized("app"));

        // The header mark is drawn in code, so there is no image file that can fail to load.
        AppMarkHost().Child(telaviva::host::MakeAppMark(32));

        const winrt::hstring refreshText = localized("flyout.refresh");
        Microsoft::UI::Xaml::Controls::ToolTipService::SetToolTip(RefreshButton(), winrt::box_value(refreshText));
        Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(RefreshButton(), refreshText);
        RefreshButton().Click([this](auto const&, auto const&) {
            if (actions_ != nullptr) {
                actions_->refresh();
            }
        });

        const winrt::hstring settingsText = localized("flyout.button.settings");
        SettingsButtonText().Text(settingsText);
        Microsoft::UI::Xaml::Controls::ToolTipService::SetToolTip(SettingsButton(), winrt::box_value(settingsText));
        Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(SettingsButton(), settingsText);
        SettingsButton().Click([this](auto const&, auto const&) {
            if (actions_ != nullptr) {
                actions_->openSettings();
            }
        });

        // Opens the Windows camera privacy page; the status line itself is set in UpdateState.
        const auto cameraLink = Microsoft::UI::Xaml::Controls::HyperlinkButton{};
        cameraLink.Content(winrt::box_value(localized("cameraPrivacyLink")));
        cameraLink.Click([](auto const&, auto const&) {
            static_cast<void>(winrt::Windows::System::Launcher::LaunchUriAsync(
                winrt::Windows::Foundation::Uri{ L"ms-settings:privacy-webcam" }));
        });
        cameraLink_ = cameraLink;

        const winrt::hstring quitText = localized("flyout.button.quit");
        Microsoft::UI::Xaml::Controls::ToolTipService::SetToolTip(QuitButton(), winrt::box_value(quitText));
        Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(QuitButton(), quitText);
        QuitButton().Click([this](auto const&, auto const&) {
            if (actions_ != nullptr) {
                actions_->quit();
            }
        });

        // Escape is an accelerator on the root, so it closes the flyout wherever focus is inside it.
        Microsoft::UI::Xaml::Input::KeyboardAccelerator escape;
        escape.Key(winrt::Windows::System::VirtualKey::Escape);
        escape.Invoked([this](auto const&, Microsoft::UI::Xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args) {
            Dismiss();
            args.Handled(true);
        });
        RootGrid().KeyboardAccelerators().Append(escape);

        // Size for the empty state until the first UpdateState.
        Relayout();

        // Light dismiss: hide as soon as another window takes activation.
        Activated([this](winrt::Windows::Foundation::IInspectable const&, Microsoft::UI::Xaml::WindowActivatedEventArgs const& args)
            {
                if (args.WindowActivationState() == Microsoft::UI::Xaml::WindowActivationState::Deactivated)
                {
                    Dismiss();
                }
            });

        // DWM attributes are applied once the presenter is set. No separate first-Show hook exists
        // in this class, so they are not re-applied after Show.
        applyFrameAttributes(hwnd_);
    }

    void PopupWindow::PrepareShow()
    {
        StopFadeTimer();
        closing_ = false;
        SetClickThrough(false);
        const std::int64_t now = fadeClockMs();
        if (!telaviva::host::animationsEnabled()) {
            fade_.reset(1.0);
        }
        else if (!AppWindow().IsVisible()) {
            fade_.reset(0.0);
        }
        else {
            // Shown again during a fade: the next run starts from what is on screen.
            fade_.reset(fade_.opacityAt(now));
        }
        // A layered window needs its alpha before it is shown.
        SetAlpha(fade_.alpha(now));
    }

    void PopupWindow::StartShow()
    {
        // Showing can deactivate the window at once; that dismissal wins.
        const std::int64_t now = fadeClockMs();
        if (closing_ || fade_.opacityAt(now) >= 1.0) {
            return;
        }
        fade_.startIn(now);
        if (!StartFadeTimer()) {
            fade_.reset(1.0);
            SetAlpha(255);
        }
    }

    void PopupWindow::Dismiss()
    {
        if (closing_ || !AppWindow().IsVisible()) {
            return;
        }
        if (!telaviva::host::animationsEnabled()) {
            HideNow();
            return;
        }
        closing_ = true;
        SetClickThrough(true);
        fade_.startOut(fadeClockMs());
        if (!StartFadeTimer()) {
            HideNow();
        }
    }

    void PopupWindow::HideNow()
    {
        StopFadeTimer();
        // Hidden before the state is restored. Hiding can raise Deactivated, which must find nothing to do.
        closing_ = true;
        AppWindow().Hide();
        closing_ = false;
        SetClickThrough(false);
        fade_.reset(1.0);
    }

    void PopupWindow::OnFadeTick()
    {
        SetAlpha(fade_.alpha(fadeClockMs()));
        if (fade_.active()) {
            return;
        }
        StopFadeTimer();
        if (closing_) {
            HideNow();
        }
    }

    bool PopupWindow::StartFadeTimer()
    {
        try {
            if (!fadeTimer_) {
                auto timer = DispatcherQueue().CreateTimer();
                timer.Interval(kFadeStep);
                timer.Tick([this](auto const&, auto const&) { OnFadeTick(); });
                fadeTimer_ = timer;
            }
            fadeTimer_.Start();
            return true;
        }
        catch (const winrt::hresult_error&) {
            return false;
        }
    }

    void PopupWindow::StopFadeTimer()
    {
        if (fadeTimer_) {
            fadeTimer_.Stop();
        }
    }

    void PopupWindow::SetAlpha(std::uint8_t alpha)
    {
        // The layered style lets the whole window fade: backdrop, frame and content together. The
        // presenter can rewrite the window styles, so the style is checked at each use.
        const LONG_PTR exStyle = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
        if ((exStyle & WS_EX_LAYERED) == 0) {
            SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, exStyle | WS_EX_LAYERED);
        }
        SetLayeredWindowAttributes(hwnd_, 0, alpha, LWA_ALPHA);
    }

    void PopupWindow::SetClickThrough(bool enabled)
    {
        const LONG_PTR exStyle = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
        const LONG_PTR wanted = enabled ? (exStyle | WS_EX_TRANSPARENT) : (exStyle & ~static_cast<LONG_PTR>(WS_EX_TRANSPARENT));
        if (wanted != exStyle) {
            SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, wanted);
        }
    }

    void PopupWindow::SetActions(telaviva::host::IFlyoutActions* actions)
    {
        actions_ = actions;
        for (auto& entry : cards_) {
            auto card = entry.second.as<winrt::TelaViva::MonitorCard>();
            winrt::get_self<implementation::MonitorCard>(card)->Bind(actions_);
        }
    }

    void PopupWindow::UpdateState(const telaviva::host::FlyoutState& state)
    {
        // The header camera line is always shown; the banner above the cards only while the core is up.
        CameraStatusText().Text(winrt::hstring{ state.cameraText });
        CameraDot().Fill(cameraDotBrush(state.presence, state.presenceAttention));
        PresenceProblemText().Text(winrt::hstring{ state.presenceProblem });
        PresenceProblemText().Visibility(state.presenceProblem.empty() ? Microsoft::UI::Xaml::Visibility::Collapsed
            : Microsoft::UI::Xaml::Visibility::Visible);

        // The banner is one labelled region for screen readers: the title, then the message. The title line
        // collapses while empty, and the name is then the message alone.
        auto setBanner = [this](winrt::hstring const& title, winrt::hstring const& message) {
            CameraBannerTitle().Text(title);
            CameraBannerTitle().Visibility(title.empty() ? Microsoft::UI::Xaml::Visibility::Collapsed
                : Microsoft::UI::Xaml::Visibility::Visible);
            CameraBannerMessage().Text(message);

            std::wstring name;
            if (!title.empty()) {
                name.append(title.data(), title.size()).append(L". ");
            }
            name.append(message.data(), message.size());
            Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(CameraBanner(), winrt::hstring{ name });
        };

        // Low light replaces the attention text: it is the one state with its own wording.
        if (state.coreAvailable && state.cameraLowLight) {
            setBanner(localized("flyout.lowLight.title"), localized("flyout.lowLight.text"));
            CameraBannerAction().Content(winrt::Windows::Foundation::IInspectable{ nullptr });
            CameraBanner().Visibility(Microsoft::UI::Xaml::Visibility::Visible);
        }
        else {
            const bool showNotice = state.coreAvailable && state.cameraNotice.visible;
            setBanner(winrt::hstring{}, winrt::hstring{ state.cameraNotice.text });
            CameraBannerAction().Content(state.cameraNotice.permission ? cameraLink_
                : winrt::Windows::Foundation::IInspectable{ nullptr });
            CameraBanner().Visibility(showNotice ? Microsoft::UI::Xaml::Visibility::Visible
                : Microsoft::UI::Xaml::Visibility::Collapsed);
        }

        // Drop cards for monitors that are gone, detaching their elements from the panel.
        auto children = CardsPanel().Children();
        for (auto it = cards_.begin(); it != cards_.end();) {
            const bool present = std::any_of(state.monitors.begin(), state.monitors.end(),
                [&](const telaviva::host::MonitorCardState& monitor) { return monitor.id == it->first; });
            if (present) {
                ++it;
                continue;
            }
            uint32_t index = 0;
            if (children.IndexOf(it->second.as<Microsoft::UI::Xaml::UIElement>(), index)) {
                children.RemoveAt(index);
            }
            it = cards_.erase(it);
        }

        // Existing cards are updated in place, so a control being dragged keeps its pointer capture.
        std::vector<winrt::Windows::Foundation::IInspectable> ordered;
        ordered.reserve(state.monitors.size());
        for (const auto& monitor : state.monitors) {
            auto found = cards_.find(monitor.id);
            if (found == cards_.end()) {
                winrt::TelaViva::MonitorCard created;
                winrt::get_self<implementation::MonitorCard>(created)->Bind(actions_);
                found = cards_.emplace(monitor.id, created).first;
            }
            auto card = found->second.as<winrt::TelaViva::MonitorCard>();
            winrt::get_self<implementation::MonitorCard>(card)->Update(monitor);
            ordered.push_back(found->second);
        }

        // Reorder only when the sequence differs from the panel; then move just the elements out of place.
        bool sameOrder = children.Size() == ordered.size();
        for (uint32_t i = 0; sameOrder && i < ordered.size(); ++i) {
            winrt::Windows::Foundation::IInspectable current = children.GetAt(i);
            sameOrder = current == ordered[i];
        }
        if (!sameOrder) {
            for (uint32_t i = 0; i < ordered.size(); ++i) {
                if (i < children.Size()) {
                    winrt::Windows::Foundation::IInspectable current = children.GetAt(i);
                    if (current == ordered[i]) {
                        continue;
                    }
                }
                uint32_t from = 0;
                if (children.IndexOf(ordered[i].as<Microsoft::UI::Xaml::UIElement>(), from)) {
                    children.RemoveAt(from);
                }
                children.InsertAt(i, ordered[i].as<Microsoft::UI::Xaml::UIElement>());
            }
        }

        // While the core is down the notice replaces the cards and the empty text.
        const bool core = state.coreAvailable;
        const bool empty = state.monitors.empty();
        EmptyPanel().Visibility(core && empty ? Microsoft::UI::Xaml::Visibility::Visible : Microsoft::UI::Xaml::Visibility::Collapsed);
        CardsScroll().Visibility(core && !empty ? Microsoft::UI::Xaml::Visibility::Visible : Microsoft::UI::Xaml::Visibility::Collapsed);
        NoticePanel().Visibility(core ? Microsoft::UI::Xaml::Visibility::Collapsed : Microsoft::UI::Xaml::Visibility::Visible);

        // Relayout only when something it measures changed: section visibility, the header and footer
        // texts, and each card's rows and texts. A plain slider change leaves the window size alone.
        std::vector<size_t> layoutKey;
        const std::hash<std::wstring> hash;
        auto flag = [&layoutKey](bool on) { layoutKey.push_back(on ? size_t{ 1 } : size_t{ 0 }); };
        flag(CardsScroll().Visibility() == Microsoft::UI::Xaml::Visibility::Visible);
        flag(EmptyPanel().Visibility() == Microsoft::UI::Xaml::Visibility::Visible);
        flag(NoticePanel().Visibility() == Microsoft::UI::Xaml::Visibility::Visible);
        flag(CameraBanner().Visibility() == Microsoft::UI::Xaml::Visibility::Visible);
        flag(state.cameraLowLight);
        layoutKey.push_back(hash(state.cameraText));
        layoutKey.push_back(hash(state.presenceProblem));
        layoutKey.push_back(hash(state.cameraNotice.text));
        for (const auto& entry : ordered) {
            auto card = entry.as<winrt::TelaViva::MonitorCard>();
            layoutKey.push_back(winrt::get_self<implementation::MonitorCard>(card)->LayoutSignature());
        }
        // An empty key on the first call makes this differ, so the initial size is always applied.
        if (layoutKey != layoutKey_) {
            layoutKey_ = std::move(layoutKey);
            Relayout();
        }
    }

    void PopupWindow::Relayout()
    {
        const UINT dpi = GetDpiForWindow(hwnd_);
        const double scale = (dpi != 0 ? dpi : 96) / 96.0;
        const telaviva::PopupMetrics metrics = flyoutMetrics();

        // Measured with no height limit, so the desired height includes text scale and wrapping.
        // Cards sit inside the side margins; the header, banner, footer and empty/notice rows span the width.
        const double cardWidth = metrics.width - 2 * kCardSideMargin;
        auto measure = [](Microsoft::UI::Xaml::UIElement const& element, double width) {
            const winrt::Windows::Foundation::Size available{
                static_cast<float>(width), std::numeric_limits<float>::infinity() };
            // Applies the control templates (ToggleSwitch, Slider), so the desired height is the final one and not a smaller pre-template value.
            element.UpdateLayout();
            element.Measure(available);
            return std::max(0.0, static_cast<double>(element.DesiredSize().Height));
        };

        // The card list, or the empty/notice panel that takes its place, is the one viewport row.
        std::vector<double> rows;
        if (CardsScroll().Visibility() == Microsoft::UI::Xaml::Visibility::Visible) {
            for (auto const& child : CardsPanel().Children()) {
                rows.push_back(measure(child, cardWidth) + kCardMeasureSlack);
            }
        }
        else if (EmptyPanel().Visibility() == Microsoft::UI::Xaml::Visibility::Visible) {
            rows.push_back(measure(EmptyPanel(), metrics.width));
        }
        else if (NoticePanel().Visibility() == Microsoft::UI::Xaml::Visibility::Visible) {
            rows.push_back(measure(NoticePanel(), metrics.width));
        }

        // The camera warning sits above the list and adds its own top margin.
        double notice = 0;
        if (CameraBanner().Visibility() == Microsoft::UI::Xaml::Visibility::Visible) {
            notice = CameraBanner().Margin().Top + measure(CameraBanner(), metrics.width);
        }

        const double header = measure(HeaderRow(), metrics.width);
        const double footer = measure(FooterPanel(), metrics.width);

        // The work area is in pixels; the layout works in DIP.
        double workAreaHeight = std::numeric_limits<double>::infinity();
        MONITORINFO info{ sizeof(info) };
        if (GetMonitorInfoW(MonitorFromWindow(hwnd_, MONITOR_DEFAULTTONEAREST), &info)) {
            workAreaHeight = (info.rcWork.bottom - info.rcWork.top) / scale;
        }

        // The root has no padding; the card area's top margin is the only vertical padding left.
        const telaviva::PopupHeight layout = telaviva::computePopupHeight(rows, header, footer, notice,
            metrics.cardSpacing, 2 * kRootPadding + metrics.outerPadding, metrics.maxHeight, workAreaHeight);
        CardsScroll().VerticalScrollBarVisibility(layout.needsScroll
            ? Microsoft::UI::Xaml::Controls::ScrollBarVisibility::Auto
            : Microsoft::UI::Xaml::Controls::ScrollBarVisibility::Disabled);
        CardsScroll().MaxHeight(layout.scrollViewportHeight);
        ApplySize(metrics.width, layout.windowHeight);
    }

    void PopupWindow::ApplySize(double widthDip, double heightDip)
    {
        const UINT dpi = GetDpiForWindow(hwnd_);
        const double scale = (dpi != 0 ? dpi : 96) / 96.0;
        const int32_t width = static_cast<int32_t>(std::lround(widthDip * scale));
        // Relayout already capped the height to the work area, so rounding cannot overflow it.
        const int32_t height = static_cast<int32_t>(std::lround(heightDip * scale));

        auto appWindow = AppWindow();
        if (appWindow.IsVisible()) {
            // The flyout sits above the tray, so growing or shrinking moves the top edge only.
            const auto position = appWindow.Position();
            const auto current = appWindow.Size();
            const int32_t bottom = position.Y + current.Height;
            appWindow.MoveAndResize(winrt::Windows::Graphics::RectInt32{ position.X, bottom - height, width, height });
        }
        else {
            appWindow.Resize(winrt::Windows::Graphics::SizeInt32{ width, height });
        }
    }
}
