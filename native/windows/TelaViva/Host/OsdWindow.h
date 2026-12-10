#pragma once
#include "pch.h"
#include "Platform/OsdPlacement.h"

#include <winrt/Microsoft.UI.Composition.SystemBackdrops.h>

#include <functional>
#include <string>

namespace telaviva::host {

// The on-screen indicator's window. It is a WinUI window built in code (no XAML file) that never
// becomes active and never takes focus: a tool window, not activated, topmost and click-through.
// Content: a caption row, then a speaker or muted icon, a display-only slider and the value.
class OsdWindow {
public:
    // Creates the window once and applies the Win32 styles. The window is not shown.
    OsdWindow();
    // Closes the acrylic controller and the window.
    ~OsdWindow();
    OsdWindow(const OsdWindow&) = delete;
    OsdWindow& operator=(const OsdWindow&) = delete;

    HWND hwnd() const;

    // Sets the texts and the display-only slider. caption is already formatted; valueText has no percent sign.
    void apply(std::wstring const& caption, std::wstring const& valueText, double sliderFraction, bool muted);

    // Height in DIP of the content, measured at kOsdWidthDip DIP width. Call after apply.
    int measuredHeightDip();

    // Re-reads the backdrop settings, then moves the window to pixelRect and shows it without activation.
    // Sets the opacity back to 1 and cancels a fade-out that is still running.
    void showAt(telaviva::OsdRect const& pixelRect);

    // Fades the root to transparent in 150 ms, hides the window, then calls done (may be empty).
    // Hides at once and calls done when animations were disabled at the last showAt. A showAt before
    // the fade ends cancels it, so done is not called for that fade.
    void hide(std::function<void()> done);

    // The caption element, for the UI Automation notification.
    winrt::Microsoft::UI::Xaml::UIElement captionElement() const;

private:
    void applyBackdrop();

    winrt::Microsoft::UI::Xaml::Window window_{ nullptr };
    HWND hwnd_{};
    winrt::Microsoft::UI::Xaml::Controls::Grid root_{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBlock caption_{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::ContentControl icon_{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::Slider slider_{ nullptr };
    winrt::Microsoft::UI::Xaml::Controls::TextBlock value_{ nullptr };
    // Null while the window is opaque (high contrast, transparency off, or no acrylic support).
    winrt::Microsoft::UI::Composition::SystemBackdrops::DesktopAcrylicController acrylic_{ nullptr };
    winrt::Microsoft::UI::Xaml::Media::Animation::Storyboard fade_{ nullptr };
    // Bumped by every showAt and hide, so the completion of an earlier fade does nothing.
    unsigned generation_ = 0;
    // UISettings.AnimationsEnabled as read at the last showAt. When false, hide does not fade.
    bool animate_ = true;
    // The muted state of the icon currently shown. The constructor shows the speaker, so this starts false;
    // apply rebuilds the icon only when the state changes.
    bool mutedShown_ = false;
};

}  // namespace telaviva::host
