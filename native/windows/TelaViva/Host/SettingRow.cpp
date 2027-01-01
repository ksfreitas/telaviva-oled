// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "Host/SettingRow.h"
#include "Host/LineIcon.h"

#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Shapes.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Text.h>

#include <cmath>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace telaviva::host {

namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;
namespace xc = winrt::Microsoft::UI::Xaml::Controls;

// Application resources resolve theme keys for the active theme, so the card follows
// light, dark and high contrast without a palette of its own.
xaml::Media::Brush themeBrush(std::wstring_view key)
{
    return xaml::Application::Current().Resources().Lookup(winrt::box_value(winrt::hstring{ key })).as<xaml::Media::Brush>();
}

xaml::Style themeStyle(std::wstring_view key)
{
    return xaml::Application::Current().Resources().Lookup(winrt::box_value(winrt::hstring{ key })).as<xaml::Style>();
}

// Fill of the status dot. Ok is the styleguide's positive status color; the other kinds
// use system theme brushes so they follow light, dark and high contrast.
xaml::Media::Brush statusDotBrush(StatusKind kind)
{
    if (kind == StatusKind::Ok)
    {
        return xaml::Media::SolidColorBrush{ winrt::Windows::UI::ColorHelper::FromArgb(0xFF, 0x5E, 0xC8, 0xF2) };
    }
    if (kind == StatusKind::Warning)
    {
        return themeBrush(L"SystemFillColorCautionBrush");
    }
    if (kind == StatusKind::Error)
    {
        return themeBrush(L"SystemFillColorCriticalBrush");
    }
    return themeBrush(L"TextFillColorSecondaryBrush");
}

// Sets the dot fill, the text and the accessible name of a status line built by MakeStatusLine.
void applyStatus(xaml::FrameworkElement const& line, xaml::Shapes::Ellipse const& dot, xc::TextBlock const& label,
    StatusKind kind, winrt::hstring const& text)
{
    dot.Fill(statusDotBrush(kind));
    label.Text(text);
    xaml::Automation::AutomationProperties::SetName(line, text);
}

// Line icon for a row, by name from Host/LineIcon.h. The stroke width steps down with the size: 1.4 from
// 18 px, 1.5 from 15 px, and 1.6 below that. Decorative: the row's name carries the meaning, so Narrator skips it.
xaml::FrameworkElement makeIcon(std::wstring_view icon, double size)
{
    xaml::FrameworkElement element = MakeLineIcon(icon, size, size >= 18 ? 1.4 : (size >= 15 ? 1.5 : 1.6));
    element.HorizontalAlignment(xaml::HorizontalAlignment::Center);
    element.VerticalAlignment(xaml::VerticalAlignment::Center);
    xaml::Automation::AutomationProperties::SetAccessibilityView(element, xaml::Automation::Peers::AccessibilityView::Raw);
    return element;
}

// Card chrome shared by the new rows: system card fill and stroke, radius 4, 1 px border.
xc::Border makeCard(xaml::Thickness const& padding, xaml::UIElement const& content)
{
    xc::Border card;
    card.Background(themeBrush(L"CardBackgroundFillColorDefaultBrush"));
    card.BorderBrush(themeBrush(L"CardStrokeColorDefaultBrush"));
    card.BorderThickness(xaml::Thickness{ 1, 1, 1, 1 });
    card.CornerRadius(xaml::CornerRadius{ 4, 4, 4, 4 });
    card.Padding(padding);
    card.MinHeight(68);
    card.Child(content);
    return card;
}

// Adds a grid column. Star takes the remaining width; Pixel and Auto use the given width.
void addColumn(xc::Grid const& grid, double width, xaml::GridUnitType type)
{
    xc::ColumnDefinition column;
    column.Width(xaml::GridLength{ width, type });
    grid.ColumnDefinitions().Append(column);
}

// Header, description and the optional extra element in one vertical stack.
xc::StackPanel buildLabels(winrt::hstring const& header, winrt::hstring const& description, xaml::UIElement const& extra,
    xc::TextBlock* captionOut = nullptr)
{
    xc::TextBlock title;
    title.Text(header);
    title.Style(themeStyle(L"BodyTextBlockStyle"));
    title.TextWrapping(xaml::TextWrapping::Wrap);
    // An empty header collapses, so a row that only continues the one above has no blank first line.
    title.Visibility(header.empty() ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);

    xc::StackPanel labels;
    labels.VerticalAlignment(xaml::VerticalAlignment::Center);
    labels.Children().Append(title);

    xc::TextBlock caption;
    caption.Text(description);
    caption.Style(themeStyle(L"CaptionTextBlockStyle"));
    caption.Foreground(themeBrush(L"TextFillColorSecondaryBrush"));
    caption.TextWrapping(xaml::TextWrapping::Wrap);
    // An empty description collapses so a row without one stays as tall as its header.
    caption.Visibility(description.empty() ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);
    labels.Children().Append(caption);
    if (captionOut)
    {
        *captionOut = caption;
    }

    if (extra)
    {
        // The extra element (such as a status line) sits 4 px under the description.
        if (auto element = extra.try_as<xaml::FrameworkElement>())
        {
            element.Margin(xaml::Thickness{ 0, 4, 0, 0 });
        }
        labels.Children().Append(extra);
    }
    return labels;
}

// Body of the setting rows: an optional 20 px icon column, the text column and an optional
// trailing element (a control or a chevron) at the right. ColumnSpacing is uniform, so the
// 20 px and 16 px gaps are spacer columns. labelsOut, when set, receives the text column.
xc::Grid buildRowBody(std::wstring_view glyph, bool withIcon, winrt::hstring const& header,
    winrt::hstring const& description, xaml::UIElement const& extra, xaml::UIElement const& trailing,
    xc::StackPanel* labelsOut = nullptr, xc::TextBlock* captionOut = nullptr)
{
    xc::Grid grid;
    int column = 0;

    if (withIcon)
    {
        addColumn(grid, 20, xaml::GridUnitType::Pixel);
        // An empty icon name leaves the column blank, so the text stays aligned across rows.
        if (!glyph.empty())
        {
            auto icon = makeIcon(glyph, 16);
            xc::Grid::SetColumn(icon, column);
            grid.Children().Append(icon);
        }
        ++column;

        addColumn(grid, 20, xaml::GridUnitType::Pixel);
        ++column;
    }

    addColumn(grid, 1, xaml::GridUnitType::Star);
    auto labels = buildLabels(header, description, extra, captionOut);
    if (labelsOut)
    {
        *labelsOut = labels;
    }
    xc::Grid::SetColumn(labels, column);
    grid.Children().Append(labels);
    ++column;

    if (trailing)
    {
        addColumn(grid, 16, xaml::GridUnitType::Pixel);
        ++column;

        addColumn(grid, 0, xaml::GridUnitType::Auto);
        if (auto element = trailing.try_as<xaml::FrameworkElement>())
        {
            // The default ToggleSwitch template reserves 154 px, which would leave the track away from the right edge.
            if (trailing.try_as<xc::ToggleSwitch>())
            {
                element.MinWidth(0);
                // The default template also keeps 12 px at the right; the negative margin aligns the track with the card padding.
                element.Margin(xaml::Thickness{ 0, 0, -12, 0 });
            }
            if (trailing.try_as<xc::ComboBox>())
            {
                // The design sizes a trailing combo box at 160 px wide and 32 px tall.
                element.MinWidth(160);
                element.Height(32);
            }
            element.VerticalAlignment(xaml::VerticalAlignment::Center);
            element.HorizontalAlignment(xaml::HorizontalAlignment::Right);
            xc::Grid::SetColumn(element, column);
        }
        grid.Children().Append(trailing);
    }
    return grid;
}

// Adds the element to rows when it is a Border card. Other elements and nullptr are skipped.
void collectCard(xaml::FrameworkElement const& element, std::vector<xc::Border>& rows)
{
    if (!element)
    {
        return;
    }
    if (auto card = element.try_as<xc::Border>())
    {
        rows.push_back(card);
    }
}

// Rounds the outer corners of a stack of cards. The top corners are rounded only when roundTop is
// set (a group under a parent card); the bottom corners of the last row are always rounded. Inner
// rows stay square, so the joined borders read as one card.
void setGroupCorners(std::vector<xc::Border> const& rows, bool roundTop)
{
    for (std::size_t i = 0; i < rows.size(); ++i)
    {
        double top = (i == 0 && roundTop) ? 4.0 : 0.0;
        double bottom = (i + 1 == rows.size()) ? 4.0 : 0.0;
        rows[i].CornerRadius(xaml::CornerRadius{ top, top, bottom, bottom });
    }
}

// Sets the text column to 45% opacity while any of the controls is disabled.
void applyChildDimming(xc::StackPanel const& labels, std::vector<winrt::weak_ref<xc::Control>> const& controls)
{
    bool disabled = false;
    for (auto const& weak : controls)
    {
        if (auto control = weak.get())
        {
            disabled = disabled || !control.IsEnabled();
        }
    }
    labels.Opacity(disabled ? 0.45 : 1.0);
}

// Watches the control, or the Control children of a panel (a number box with its unit), so the text
// column dims with it. The handlers capture the text column by value and the controls weakly: a strong
// capture would form a cycle through the control's own event handler.
void bindChildDimming(xc::StackPanel const& labels, xaml::UIElement const& control)
{
    std::vector<winrt::weak_ref<xc::Control>> controls;
    if (auto single = control.try_as<xc::Control>())
    {
        controls.emplace_back(single);
    }
    else if (auto panel = control.try_as<xc::Panel>())
    {
        for (auto const& child : panel.Children())
        {
            if (auto nested = child.try_as<xc::Control>())
            {
                controls.emplace_back(nested);
            }
        }
    }
    if (controls.empty())
    {
        return;
    }

    // Initial state at creation, then on every change of any watched control.
    applyChildDimming(labels, controls);
    for (auto const& weak : controls)
    {
        if (auto watched = weak.get())
        {
            watched.IsEnabledChanged([labels, controls](auto const&, auto const&) {
                applyChildDimming(labels, controls);
            });
        }
    }
}

// Shows the value as a whole percent beside the slider, and as the slider's item status for screen readers.
void setPercentText(xc::Slider const& slider, xc::TextBlock const& label, double value)
{
    const winrt::hstring text{ std::to_wstring(std::lround(value)) + L"%" };
    label.Text(text);
    xaml::Automation::AutomationProperties::SetItemStatus(slider, text);
}

}  // namespace

xaml::FrameworkElement MakeCaption(winrt::hstring const& text)
{
    xc::TextBlock caption;
    caption.Text(text);
    caption.Style(themeStyle(L"CaptionTextBlockStyle"));
    caption.Foreground(themeBrush(L"TextFillColorSecondaryBrush"));
    caption.TextWrapping(xaml::TextWrapping::Wrap);
    return caption;
}

xaml::FrameworkElement MakeSectionHeader(winrt::hstring const& text)
{
    return MakeSectionHeader(text, false);
}

xaml::FrameworkElement MakeStatusLine(StatusKind kind, winrt::hstring const& text)
{
    return MakeStatusLine(kind, text, false);
}

xaml::FrameworkElement MakeStatusLine(StatusKind kind, winrt::hstring const& text, bool compact)
{
    xaml::Shapes::Ellipse dot;
    dot.Width(8);
    dot.Height(8);
    dot.VerticalAlignment(xaml::VerticalAlignment::Center);

    xc::TextBlock label;
    label.Style(themeStyle(compact ? L"CaptionTextBlockStyle" : L"BodyTextBlockStyle"));
    label.TextWrapping(xaml::TextWrapping::Wrap);
    label.VerticalAlignment(xaml::VerticalAlignment::Center);

    xc::ColumnDefinition dotColumn;
    dotColumn.Width(xaml::GridLength{ 0, xaml::GridUnitType::Auto });
    xc::ColumnDefinition textColumn;
    textColumn.Width(xaml::GridLength{ 1, xaml::GridUnitType::Star });

    // A Grid rather than a horizontal StackPanel: the text column takes the remaining width, so the text wraps.
    xc::Grid line;
    line.ColumnDefinitions().Append(dotColumn);
    line.ColumnDefinitions().Append(textColumn);
    line.ColumnSpacing(8);

    xc::Grid::SetColumn(dot, 0);
    line.Children().Append(dot);
    xc::Grid::SetColumn(label, 1);
    line.Children().Append(label);

    // One automation element: the line is a Content element named by its text, and both children are Raw,
    // so screen readers announce the text once and skip the dot and the label.
    xaml::Automation::AutomationProperties::SetAccessibilityView(line, xaml::Automation::Peers::AccessibilityView::Content);
    xaml::Automation::AutomationProperties::SetAccessibilityView(dot, xaml::Automation::Peers::AccessibilityView::Raw);
    xaml::Automation::AutomationProperties::SetAccessibilityView(label, xaml::Automation::Peers::AccessibilityView::Raw);

    applyStatus(line, dot, label, kind, text);
    return line;
}

void UpdateStatusLine(xaml::FrameworkElement const& line, StatusKind kind, winrt::hstring const& text)
{
    // MakeStatusLine adds the dot and the text label as children. They are found by type,
    // so the order of the children is not relied on.
    xaml::Shapes::Ellipse dot{ nullptr };
    xc::TextBlock label{ nullptr };
    auto panel = line.as<xc::Panel>();
    for (auto const& child : panel.Children())
    {
        if (!dot)
        {
            dot = child.try_as<xaml::Shapes::Ellipse>();
        }
        if (!label)
        {
            label = child.try_as<xc::TextBlock>();
        }
    }
    applyStatus(line, dot, label, kind, text);
}

xaml::FrameworkElement MakeSettingRow(std::wstring_view glyph, winrt::hstring const& header, winrt::hstring const& description,
    xaml::UIElement const& control, xaml::UIElement const& extra)
{
    auto row = makeCard(xaml::Thickness{ 16, 12, 16, 12 }, buildRowBody(glyph, true, header, description, extra, control));
    xaml::Automation::AutomationProperties::SetName(row, header);
    return row;
}

xaml::FrameworkElement MakeChildRow(winrt::hstring const& header, winrt::hstring const& description,
    xaml::UIElement const& control, xaml::UIElement const& extra, xc::TextBlock* descriptionOut)
{
    // No icon column: the left padding indents the row under its parent.
    xc::StackPanel labels{ nullptr };
    auto row = makeCard(xaml::Thickness{ 58, 12, 16, 12 },
        buildRowBody(L"", false, header, description, extra, control, &labels, descriptionOut));
    if (control)
    {
        bindChildDimming(labels, control);
    }
    xaml::Automation::AutomationProperties::SetName(row, header);
    return row;
}

xaml::FrameworkElement MakeSettingGroup(xaml::FrameworkElement const& parent, std::vector<xaml::FrameworkElement> const& children)
{
    std::vector<xc::Border> rows;
    collectCard(parent, rows);
    for (auto const& child : children)
    {
        collectCard(child, rows);
    }
    setGroupCorners(rows, true);

    // Spacing -1 makes the 1 px borders of neighbouring rows overlap instead of doubling.
    xc::StackPanel group;
    group.Spacing(-1);
    for (auto const& row : rows)
    {
        group.Children().Append(row);
    }
    return group;
}

xaml::FrameworkElement MakeChevronRow(std::wstring_view glyph, winrt::hstring const& header,
    winrt::hstring const& description, std::function<void()> onInvoke)
{
    // The button is transparent and borderless, so the card's fill and stroke show through.
    xc::Button button;
    button.HorizontalAlignment(xaml::HorizontalAlignment::Stretch);
    button.VerticalAlignment(xaml::VerticalAlignment::Stretch);
    button.HorizontalContentAlignment(xaml::HorizontalAlignment::Stretch);
    button.Padding(xaml::Thickness{ 0, 0, 0, 0 });
    button.BorderThickness(xaml::Thickness{ 0, 0, 0, 0 });
    button.Background(xaml::Media::SolidColorBrush{ winrt::Windows::UI::Colors::Transparent() });

    // The row padding sits on the content, because the button itself has no padding.
    auto body = buildRowBody(glyph, true, header, description, nullptr, makeIcon(L"chevron-down", 12));
    body.Margin(xaml::Thickness{ 16, 12, 16, 12 });
    button.Content(body);

    button.Click([onInvoke](auto const&, auto const&) {
        if (onInvoke)
        {
            onInvoke();
        }
    });

    xaml::Automation::AutomationProperties::SetName(button, header);
    xaml::Automation::AutomationProperties::SetHelpText(button, description);
    return makeCard(xaml::Thickness{ 0, 0, 0, 0 }, button);
}

xaml::FrameworkElement MakeSettingExpander(std::wstring_view glyph, winrt::hstring const& header,
    xaml::UIElement const& extra, std::vector<xaml::FrameworkElement> const& children)
{
    xc::Expander expander;
    expander.HorizontalAlignment(xaml::HorizontalAlignment::Stretch);
    expander.HorizontalContentAlignment(xaml::HorizontalAlignment::Stretch);
    expander.IsExpanded(true);
    expander.Header(buildRowBody(glyph, true, header, L"", extra, nullptr));

    std::vector<xc::Border> cards;
    for (auto const& child : children)
    {
        collectCard(child, cards);
    }
    // The first child sits directly under the header, so only the last child's bottom is rounded.
    setGroupCorners(cards, false);

    xc::StackPanel content;
    content.Spacing(-1);
    for (auto const& card : cards)
    {
        content.Children().Append(card);
    }
    expander.Content(content);

    xaml::Automation::AutomationProperties::SetName(expander, header);
    return expander;
}

xaml::FrameworkElement MakeNoteBar(winrt::hstring const& title, winrt::hstring const& text, winrt::hstring const& buttonText,
    std::function<void()> onClick)
{
    // Leading 16 px accent badge with an "i" glyph. The whole badge is decorative, so Narrator skips it.
    xc::Grid badge;
    badge.Width(16);
    badge.Height(16);
    badge.VerticalAlignment(xaml::VerticalAlignment::Center);
    xaml::Automation::AutomationProperties::SetAccessibilityView(badge, xaml::Automation::Peers::AccessibilityView::Raw);

    xaml::Shapes::Ellipse disc;
    disc.Width(16);
    disc.Height(16);
    disc.Fill(themeBrush(L"AccentFillColorDefaultBrush"));
    badge.Children().Append(disc);

    xc::TextBlock letter;
    letter.Text(L"i");
    letter.FontSize(11);
    letter.FontWeight(winrt::Windows::UI::Text::FontWeights::Bold());
    letter.Foreground(themeBrush(L"TextOnAccentFillColorPrimaryBrush"));
    letter.HorizontalAlignment(xaml::HorizontalAlignment::Center);
    letter.VerticalAlignment(xaml::VerticalAlignment::Center);
    badge.Children().Append(letter);

    // Title over the text. An empty title collapses, so the note has no blank first line.
    xc::TextBlock heading;
    heading.Text(title);
    heading.FontSize(14);
    heading.FontWeight(winrt::Windows::UI::Text::FontWeights::SemiBold());
    heading.TextWrapping(xaml::TextWrapping::Wrap);
    heading.Visibility(title.empty() ? xaml::Visibility::Collapsed : xaml::Visibility::Visible);

    xc::TextBlock body;
    body.Text(text);
    body.Style(themeStyle(L"CaptionTextBlockStyle"));
    body.Foreground(themeBrush(L"TextFillColorSecondaryBrush"));
    body.TextWrapping(xaml::TextWrapping::Wrap);

    xc::StackPanel labels;
    labels.Spacing(2);
    labels.VerticalAlignment(xaml::VerticalAlignment::Center);
    labels.Children().Append(heading);
    labels.Children().Append(body);

    xc::Button action;
    action.Content(winrt::box_value(buttonText));
    action.VerticalAlignment(xaml::VerticalAlignment::Center);
    xaml::Automation::AutomationProperties::SetName(action, buttonText);
    action.Click([onClick](auto const&, auto const&) {
        if (onClick)
        {
            onClick();
        }
    });

    xc::Grid content;
    content.ColumnSpacing(12);
    addColumn(content, 0, xaml::GridUnitType::Auto);
    addColumn(content, 1, xaml::GridUnitType::Star);
    addColumn(content, 0, xaml::GridUnitType::Auto);

    xc::Grid::SetColumn(badge, 0);
    content.Children().Append(badge);
    xc::Grid::SetColumn(labels, 1);
    content.Children().Append(labels);
    xc::Grid::SetColumn(action, 2);
    content.Children().Append(action);

    // Card chrome as the other setting cards: system fill and stroke, radius 4, 1 px border, padding 16/12.
    xc::Border card;
    card.Background(themeBrush(L"CardBackgroundFillColorDefaultBrush"));
    card.BorderBrush(themeBrush(L"CardStrokeColorDefaultBrush"));
    card.BorderThickness(xaml::Thickness{ 1, 1, 1, 1 });
    card.CornerRadius(xaml::CornerRadius{ 4, 4, 4, 4 });
    card.Padding(xaml::Thickness{ 16, 12, 16, 12 });
    card.Child(content);

    // The card is one automation element named by its title, so the note is announced once.
    xaml::Automation::AutomationProperties::SetName(card, title);
    return card;
}

xaml::FrameworkElement MakeSectionHeader(winrt::hstring const& text, bool first)
{
    xc::TextBlock header;
    header.Text(text);
    header.Style(themeStyle(L"BodyStrongTextBlockStyle"));
    header.Margin(xaml::Thickness{ 0, first ? 0.0 : 20.0, 0, 4 });
    // Screen readers jump between section headings; the page title is level 1.
    xaml::Automation::AutomationProperties::SetHeadingLevel(header, xaml::Automation::Peers::AutomationHeadingLevel::Level2);
    return header;
}

UnitNumberBox MakeNumberBox(double minimum, double maximum, double value, double smallChange, std::wstring_view unit)
{
    xc::NumberBox box;
    box.SpinButtonPlacementMode(xc::NumberBoxSpinButtonPlacementMode::Compact);
    box.Minimum(minimum);
    box.Maximum(maximum);
    box.Value(value);
    box.SmallChange(smallChange);
    // Invalid text is overwritten with the last valid value; an out-of-range value is clamped by the control.
    box.ValidationMode(xc::NumberBoxValidationMode::InvalidInputOverwritten);
    box.Width(120);
    box.Height(32);

    xc::TextBlock suffix;
    suffix.Text(winrt::hstring{ unit });
    suffix.FontSize(14);
    suffix.VerticalAlignment(xaml::VerticalAlignment::Center);
    suffix.MinWidth(14);
    suffix.Margin(xaml::Thickness{ 8, 0, 0, 0 });
    // Decorative: the unit is visual only, and the box is the accessible control.
    xaml::Automation::AutomationProperties::SetAccessibilityView(suffix, xaml::Automation::Peers::AccessibilityView::Raw);

    xc::StackPanel element;
    element.Orientation(xc::Orientation::Horizontal);
    element.Children().Append(box);
    element.Children().Append(suffix);

    UnitNumberBox result;
    result.box = box;
    result.element = element;
    return result;
}

PercentSlider MakePercentSlider(double minimum, double maximum, double value, double step, winrt::hstring const& name)
{
    xc::Slider slider;
    slider.Minimum(minimum);
    slider.Maximum(maximum);
    slider.Value(value);
    slider.StepFrequency(step);
    slider.SmallChange(step);
    slider.LargeChange(2 * step);
    slider.SnapsTo(xc::Primitives::SliderSnapsTo::StepValues);
    slider.Width(160);
    slider.VerticalAlignment(xaml::VerticalAlignment::Center);
    xaml::Automation::AutomationProperties::SetName(slider, name);

    xc::TextBlock label;
    label.FontSize(14);
    // Wide enough for "NN%", so the row does not shift as the value changes between two and three digits.
    label.MinWidth(40);
    label.VerticalAlignment(xaml::VerticalAlignment::Center);
    label.Margin(xaml::Thickness{ 8, 0, 0, 0 });
    // Decorative: the slider's item status carries the percent for screen readers.
    xaml::Automation::AutomationProperties::SetAccessibilityView(label, xaml::Automation::Peers::AccessibilityView::Raw);
    setPercentText(slider, label, slider.Value());
    slider.ValueChanged([label](auto const& sender, auto const&) {
        const auto current = sender.as<xc::Slider>();
        setPercentText(current, label, current.Value());
    });

    xc::StackPanel element;
    element.Orientation(xc::Orientation::Horizontal);
    element.Children().Append(slider);
    element.Children().Append(label);

    PercentSlider result;
    result.slider = slider;
    result.element = element;
    return result;
}

}  // namespace telaviva::host
