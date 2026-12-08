#pragma once
#include "pch.h"

namespace telaviva::host {

// Windows 11 setting card: header and optional description on the left, the control
// on the right. Colors and text styles come from system theme resources, except the Ok
// status dot, which uses the styleguide's positive color (see MakeStatusLine).
// A ToggleSwitch control is shrunk to its track so it sits on the right edge.
winrt::Microsoft::UI::Xaml::FrameworkElement MakeSettingRow(
    winrt::hstring const& header, winrt::hstring const& description,
    winrt::Microsoft::UI::Xaml::UIElement const& control);

// Secondary text for help under a row and for empty states.
winrt::Microsoft::UI::Xaml::FrameworkElement MakeCaption(winrt::hstring const& text);

// Group label above a set of rows.
winrt::Microsoft::UI::Xaml::FrameworkElement MakeSectionHeader(winrt::hstring const& text);

// Status kind for MakeStatusLine. Ok uses the styleguide's positive color, Neutral uses
// secondary text, and Warning and Error use the system caution and critical fills.
enum class StatusKind { Ok, Neutral, Warning, Error };

// Status line: a small colored dot followed by the text. The whole line is one automation
// element named by the text, so color is never the only signal.
winrt::Microsoft::UI::Xaml::FrameworkElement MakeStatusLine(StatusKind kind, winrt::hstring const& text);

// Updates a status line in place, so a page that refreshes its status does not rebuild it.
// line must come from MakeStatusLine.
void UpdateStatusLine(winrt::Microsoft::UI::Xaml::FrameworkElement const& line, StatusKind kind, winrt::hstring const& text);

// Number box for a setting row, with inline spin buttons. A value outside [minimum, maximum]
// is clamped to the nearer bound, and invalid text is overwritten with the last valid value.
// Put the unit in the row description, not in the box.
winrt::Microsoft::UI::Xaml::Controls::NumberBox MakeNumberBox(double minimum, double maximum, double value, double smallChange);

}  // namespace telaviva::host
