#include "pch.h"
#include "Host/OsdWindow.h"
#include "microsoft.ui.xaml.window.h"

#include <winrt/Microsoft.UI.Composition.SystemBackdrops.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.UI.ViewManagement.h>

#include <dwmapi.h>

#include <cmath>
#include <cstdint>
#include <limits>
#include <string_view>

namespace telaviva::host {

namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;
namespace xc = winrt::Microsoft::UI::Xaml::Controls;
namespace backdrops = winrt::Microsoft::UI::Composition::SystemBackdrops;

// The DWM enums are referenced by value: the SDK headers gate them behind newer NTDDI versions.
constexpr DWORD kDwmwaWindowCornerPreference = 33;
constexpr DWORD kDwmwcpRound = 2;

// Segoe Fluent Icons code points: the speaker, and the speaker with a cross for muted.
constexpr wchar_t kGlyphVolume[] = L"\xE767";
constexpr wchar_t kGlyphMuted[] = L"\xE74F";

// The window is kOsdWidthDip DIP wide, and the content is measured at this width.
constexpr float kWidthDip = static_cast<float>(telaviva::kOsdWidthDip);

// Fade-out length of 150 ms, in the 100 ns ticks that TimeSpan uses.
constexpr std::int64_t kTicksPerMillisecond = 10'000;
constexpr std::int64_t kFadeTicks = 150 * kTicksPerMillisecond;

// Application resources resolve theme keys for the active theme, so the window follows light,
// dark and high contrast without a palette of its own.
xaml::Media::Brush themeBrush(std::wstring_view key)
{
    return xaml::Application::Current().Resources().Lookup(winrt::box_value(winrt::hstring{ key })).as<xaml::Media::Brush>();
}

// Same rule as PopupWindow: the system background decides light or dark.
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

bool isHighContrast()
{
    try {
        return winrt::Windows::UI::ViewManagement::AccessibilitySettings{}.HighContrast();
    }
    catch (const winrt::hresult_error&) {
        return false;
    }
}

// Transparency effects are a user setting; with them off the window is opaque.
bool advancedEffectsEnabled()
{
    try {
        return winrt::Windows::UI::ViewManagement::UISettings{}.AdvancedEffectsEnabled();
    }
    catch (const winrt::hresult_error&) {
        return true;
    }
}

bool animationsEnabled()
{
    try {
        return winrt::Windows::UI::ViewManagement::UISettings{}.AnimationsEnabled();
    }
    catch (const winrt::hresult_error&) {
        return true;
    }
}

}  // namespace

OsdWindow::OsdWindow()
{
    window_ = winrt::Microsoft::UI::Xaml::Window{};

    // Unpackaged WinUI gives the window its HWND only through IWindowNative.
    window_.as<::IWindowNative>()->get_WindowHandle(&hwnd_);

    // An overlapped presenter with no frame: the window is never resized, and it stays on top.
    auto presenter = winrt::Microsoft::UI::Windowing::OverlappedPresenter::Create();
    presenter.IsResizable(false);
    presenter.IsMaximizable(false);
    presenter.IsMinimizable(false);
    presenter.SetBorderAndTitleBar(false, false);
    presenter.IsAlwaysOnTop(true);
    auto appWindow = window_.AppWindow();
    appWindow.SetPresenter(presenter);
    appWindow.IsShownInSwitchers(false);

    // Tool window (no taskbar or Alt+Tab entry), no activation, topmost and click-through:
    // the window never takes focus or input.
    const LONG_PTR exStyle = GetWindowLongPtrW(hwnd_, GWL_EXSTYLE);
    SetWindowLongPtrW(hwnd_, GWL_EXSTYLE, exStyle | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST | WS_EX_TRANSPARENT);
    SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_FRAMECHANGED | SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);

    // Rounded corners as in PopupWindow. Pre-Windows 11 builds ignore the attribute, so the failure is not actionable.
    DWORD corner = kDwmwcpRound;
    DwmSetWindowAttribute(hwnd_, kDwmwaWindowCornerPreference, &corner, sizeof(corner));

    // Row 1: the caption (monitor and label), in secondary text.
    caption_ = xc::TextBlock{};
    caption_.FontSize(12);
    caption_.Foreground(themeBrush(L"TextFillColorSecondaryBrush"));
    caption_.TextWrapping(xaml::TextWrapping::Wrap);

    // Row 2: the glyph, a display-only slider and the value. The glyph and the slider are kept
    // out of the accessibility tree; the notification carries the announcement.
    icon_ = xc::FontIcon{};
    icon_.FontFamily(xaml::Media::FontFamily{ L"Segoe Fluent Icons" });
    icon_.FontSize(18);
    icon_.VerticalAlignment(xaml::VerticalAlignment::Center);
    xaml::Automation::AutomationProperties::SetAccessibilityView(icon_, xaml::Automation::Peers::AccessibilityView::Raw);

    slider_ = xc::Slider{};
    slider_.Minimum(0);
    slider_.Maximum(1);
    slider_.IsHitTestVisible(false);
    slider_.IsTabStop(false);
    slider_.VerticalAlignment(xaml::VerticalAlignment::Center);
    xaml::Automation::AutomationProperties::SetAccessibilityView(slider_, xaml::Automation::Peers::AccessibilityView::Raw);

    value_ = xc::TextBlock{};
    value_.FontSize(14);
    value_.MinWidth(36);
    value_.TextAlignment(xaml::TextAlignment::Right);
    value_.VerticalAlignment(xaml::VerticalAlignment::Center);

    xc::ColumnDefinition iconColumn;
    iconColumn.Width(xaml::GridLength{ 0, xaml::GridUnitType::Auto });
    xc::ColumnDefinition sliderColumn;
    sliderColumn.Width(xaml::GridLength{ 1, xaml::GridUnitType::Star });
    xc::ColumnDefinition valueColumn;
    valueColumn.Width(xaml::GridLength{ 0, xaml::GridUnitType::Auto });

    xc::Grid sliderRow;
    sliderRow.ColumnDefinitions().Append(iconColumn);
    sliderRow.ColumnDefinitions().Append(sliderColumn);
    sliderRow.ColumnDefinitions().Append(valueColumn);
    sliderRow.ColumnSpacing(12);
    xc::Grid::SetColumn(icon_, 0);
    xc::Grid::SetColumn(slider_, 1);
    xc::Grid::SetColumn(value_, 2);
    sliderRow.Children().Append(icon_);
    sliderRow.Children().Append(slider_);
    sliderRow.Children().Append(value_);

    xc::StackPanel body;
    body.Spacing(8);
    body.Children().Append(caption_);
    body.Children().Append(sliderRow);

    // The root carries the margins and the background, so an opaque fill covers the whole window.
    root_ = xc::Grid{};
    root_.Padding(xaml::Thickness{ 16, 10, 16, 12 });
    root_.Children().Append(body);
    window_.Content(root_);
}

OsdWindow::~OsdWindow()
{
    if (fade_) {
        fade_.Stop();
        fade_ = nullptr;
    }
    if (acrylic_) {
        acrylic_.Close();
        acrylic_ = nullptr;
    }
    if (window_) {
        window_.Close();
        window_ = nullptr;
    }
}

HWND OsdWindow::hwnd() const
{
    return hwnd_;
}

void OsdWindow::apply(std::wstring const& caption, std::wstring const& valueText, double sliderFraction, bool muted)
{
    caption_.Text(winrt::hstring{ caption });
    const wchar_t* glyph = muted ? kGlyphMuted : kGlyphVolume;
    icon_.Glyph(glyph);
    slider_.Value(sliderFraction);
    value_.Text(winrt::hstring{ valueText });
}

int OsdWindow::measuredHeightDip()
{
    // Measured at the window width with no height limit, so the height includes the margins and any wrapping.
    root_.Measure(winrt::Windows::Foundation::Size{ kWidthDip, std::numeric_limits<float>::infinity() });
    return static_cast<int>(std::ceil(root_.DesiredSize().Height));
}

void OsdWindow::showAt(telaviva::OsdRect const& pixelRect)
{
    // A fade that is still running is stopped; its completion sees the new generation and does nothing.
    ++generation_;
    if (fade_) {
        fade_.Stop();
        fade_ = nullptr;
    }
    root_.Opacity(1.0);
    // The caption brush, the backdrop and the animation setting are read at every show, not only when
    // the window is created, so a theme change applies from the next show.
    caption_.Foreground(themeBrush(L"TextFillColorSecondaryBrush"));
    animate_ = animationsEnabled();
    applyBackdrop();

    SetWindowPos(hwnd_, HWND_TOPMOST, pixelRect.left, pixelRect.top,
        pixelRect.right - pixelRect.left, pixelRect.bottom - pixelRect.top, SWP_NOACTIVATE);
    ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
}

void OsdWindow::hide(std::function<void()> done)
{
    // A show or another hide makes an earlier fade stale, so that fade's completion does nothing.
    const unsigned token = ++generation_;
    if (fade_) {
        fade_.Stop();
        fade_ = nullptr;
    }

    if (!animate_) {
        ShowWindow(hwnd_, SW_HIDE);
        if (done) {
            done();
        }
        return;
    }

    // The fade runs from the current opacity to 0 on the root, which is the whole window content.
    xaml::Media::Animation::DoubleAnimation fadeOut;
    fadeOut.To(0.0);
    fadeOut.Duration(xaml::DurationHelper::FromTimeSpan(winrt::Windows::Foundation::TimeSpan{ kFadeTicks }));
    xaml::Media::Animation::Storyboard::SetTarget(fadeOut, root_);
    xaml::Media::Animation::Storyboard::SetTargetProperty(fadeOut, L"Opacity");

    xaml::Media::Animation::Storyboard storyboard;
    storyboard.Children().Append(fadeOut);
    storyboard.Completed([this, token, done = std::move(done)](auto const&, auto const&) {
        if (token != generation_) {
            return;
        }
        ShowWindow(hwnd_, SW_HIDE);
        if (done) {
            done();
        }
    });
    fade_ = storyboard;
    storyboard.Begin();
}

winrt::Microsoft::UI::Xaml::UIElement OsdWindow::captionElement() const
{
    return caption_;
}

void OsdWindow::applyBackdrop()
{
    // Read at every show, so a change to the accessibility or transparency settings applies from the next show.
    const bool opaque = isHighContrast() || !advancedEffectsEnabled() || !backdrops::DesktopAcrylicController::IsSupported();
    if (opaque) {
        if (acrylic_) {
            acrylic_.Close();
            acrylic_ = nullptr;
        }
        root_.Background(themeBrush(L"SolidBackgroundFillColorBaseBrush"));
        return;
    }

    // The acrylic is drawn by the controller, not by the stock backdrop: a window that is never
    // active would make the stock DesktopAcrylicBackdrop fall back to a solid color.
    root_.Background(nullptr);
    if (!acrylic_) {
        acrylic_ = backdrops::DesktopAcrylicController{};
        acrylic_.AddSystemBackdropTarget(window_.as<winrt::Microsoft::UI::Composition::ICompositionSupportsSystemBackdrop>());
    }

    backdrops::SystemBackdropConfiguration configuration;
    // Input stays active so the acrylic keeps its active look while the window is never activated.
    configuration.IsInputActive(true);
    configuration.Theme(isDarkTheme() ? backdrops::SystemBackdropTheme::Dark : backdrops::SystemBackdropTheme::Light);
    acrylic_.SetSystemBackdropConfiguration(configuration);
}

}  // namespace telaviva::host
