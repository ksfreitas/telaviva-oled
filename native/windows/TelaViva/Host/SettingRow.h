#pragma once
#include "pch.h"

#include <winrt/Microsoft.UI.Xaml.Controls.h>

#include <functional>
#include <string_view>
#include <vector>

namespace telaviva::host {

// Setting card with a 20 px icon column (icon name from Host/LineIcon.h; an empty name leaves
// the 20 px column blank), the header and description, the control at the right, and an optional
// extra element (such as a status line) under the description.
winrt::Microsoft::UI::Xaml::FrameworkElement MakeSettingRow(
    std::wstring_view icon, winrt::hstring const& header, winrt::hstring const& description,
    winrt::Microsoft::UI::Xaml::UIElement const& control, winrt::Microsoft::UI::Xaml::UIElement const& extra = nullptr);

// Attached row under a setting card: the same card look, no icon column, indented 58 px on the left.
// control may be nullptr for a text-only row. The text dims while a control in the row is disabled.
// descriptionOut, when set, receives the description text block, so the caller can change its text later; the block
// is collapsed while the description is empty, as in every row.
winrt::Microsoft::UI::Xaml::FrameworkElement MakeChildRow(
    winrt::hstring const& header, winrt::hstring const& description,
    winrt::Microsoft::UI::Xaml::UIElement const& control, winrt::Microsoft::UI::Xaml::UIElement const& extra = nullptr,
    winrt::Microsoft::UI::Xaml::Controls::TextBlock* descriptionOut = nullptr);

// Vertical stack of a parent card and its attached child rows, so the borders join and the
// outer corners are rounded. Elements that are not Border cards (or nullptr) are ignored.
winrt::Microsoft::UI::Xaml::FrameworkElement MakeSettingGroup(
    winrt::Microsoft::UI::Xaml::FrameworkElement const& parent,
    std::vector<winrt::Microsoft::UI::Xaml::FrameworkElement> const& children);

// Setting-card row whose whole surface is one button, with a chevron at the right. onInvoke runs
// on click. The button's automation name is the header and its help text the description.
winrt::Microsoft::UI::Xaml::FrameworkElement MakeChevronRow(
    std::wstring_view icon, winrt::hstring const& header, winrt::hstring const& description,
    std::function<void()> onInvoke);

// Expander whose header is a setting-row layout (icon, header, extra under it) and whose content
// is the attached child rows. It starts expanded.
winrt::Microsoft::UI::Xaml::FrameworkElement MakeSettingExpander(
    std::wstring_view icon, winrt::hstring const& header,
    winrt::Microsoft::UI::Xaml::UIElement const& extra,
    std::vector<winrt::Microsoft::UI::Xaml::FrameworkElement> const& children);

// Informational note card that stays open, with a 16 px "i" badge, the title over the text (the title
// collapses when empty) and one action button that runs onClick. The card's automation name is the title.
winrt::Microsoft::UI::Xaml::FrameworkElement MakeNoteBar(
    winrt::hstring const& title, winrt::hstring const& text, winrt::hstring const& buttonText,
    std::function<void()> onClick);

// Secondary text for help under a row and for empty states.
winrt::Microsoft::UI::Xaml::FrameworkElement MakeCaption(winrt::hstring const& text);

// Group label above a set of rows, with a 20 px gap above and a 4 px gap below.
winrt::Microsoft::UI::Xaml::FrameworkElement MakeSectionHeader(winrt::hstring const& text);

// Group label with the top gap removed when first is true, so the first section sits at the top
// of the page. Still a level 2 heading.
winrt::Microsoft::UI::Xaml::FrameworkElement MakeSectionHeader(winrt::hstring const& text, bool first);

// Status kind for MakeStatusLine. Ok uses the styleguide's positive color, Neutral uses
// secondary text, and Warning and Error use the system caution and critical fills.
enum class StatusKind { Ok, Neutral, Warning, Error };

// Status line: a small colored dot followed by the text. The whole line is one automation
// element named by the text, so color is never the only signal.
winrt::Microsoft::UI::Xaml::FrameworkElement MakeStatusLine(StatusKind kind, winrt::hstring const& text);

// Status line whose text uses the 12 px caption style when compact is true (for use inside a row),
// and the body style otherwise.
winrt::Microsoft::UI::Xaml::FrameworkElement MakeStatusLine(StatusKind kind, winrt::hstring const& text, bool compact);

// Updates a status line in place, so a page that refreshes its status does not rebuild it.
// line must come from MakeStatusLine.
void UpdateStatusLine(winrt::Microsoft::UI::Xaml::FrameworkElement const& line, StatusKind kind, winrt::hstring const& text);

// A number box with its unit label: box is the control, element is the box followed by the
// unit, which is what a row takes as its control.
struct UnitNumberBox
{
    winrt::Microsoft::UI::Xaml::Controls::NumberBox box{ nullptr };
    winrt::Microsoft::UI::Xaml::FrameworkElement element{ nullptr };
};

// Compact 120 x 32 number box with the unit (such as "%" or "s") as a 14 px label after it.
// Callers set LargeChange themselves.
UnitNumberBox MakeNumberBox(double minimum, double maximum, double value, double smallChange, std::wstring_view unit);

// A slider with its value as a whole percent: element is the slider followed by the percent text, which is
// what a row takes as its control. slider is the slider itself, for reading and setting the value.
struct PercentSlider
{
    winrt::Microsoft::UI::Xaml::Controls::Slider slider{ nullptr };
    winrt::Microsoft::UI::Xaml::FrameworkElement element{ nullptr };
};

// Horizontal slider about 160 px wide that snaps to step, with the percent text beside it. The percent text
// follows the value, and the slider's automation name is name with its item status set to the same percent.
PercentSlider MakePercentSlider(double minimum, double maximum, double value, double step, winrt::hstring const& name);

}  // namespace telaviva::host
