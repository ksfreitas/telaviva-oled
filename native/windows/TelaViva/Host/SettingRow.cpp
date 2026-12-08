// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "Host/SettingRow.h"

#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Shapes.h>
#include <winrt/Windows.UI.h>

#include <string_view>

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

}  // namespace

xaml::FrameworkElement MakeSettingRow(winrt::hstring const& header, winrt::hstring const& description, xaml::UIElement const& control)
{
    xc::TextBlock title;
    title.Text(header);
    title.Style(themeStyle(L"BodyTextBlockStyle"));
    title.TextWrapping(xaml::TextWrapping::Wrap);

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

    xc::ColumnDefinition textColumn;
    textColumn.Width(xaml::GridLength{ 1, xaml::GridUnitType::Star });
    xc::ColumnDefinition controlColumn;
    controlColumn.Width(xaml::GridLength{ 0, xaml::GridUnitType::Auto });

    xc::Grid grid;
    grid.ColumnDefinitions().Append(textColumn);
    grid.ColumnDefinitions().Append(controlColumn);
    grid.ColumnSpacing(16);

    xc::Grid::SetColumn(labels, 0);
    grid.Children().Append(labels);

    // Grid attached properties take a FrameworkElement, so the UIElement is narrowed first.
    auto element = control.try_as<xaml::FrameworkElement>();
    if (element)
    {
        // The default ToggleSwitch template reserves 154 px, which would leave the track away from the right edge.
        if (control.try_as<xc::ToggleSwitch>())
        {
            element.MinWidth(0);
        }
        element.VerticalAlignment(xaml::VerticalAlignment::Center);
        element.HorizontalAlignment(xaml::HorizontalAlignment::Right);
        xc::Grid::SetColumn(element, 1);
    }
    grid.Children().Append(control);

    xc::Border card;
    card.Background(themeBrush(L"CardBackgroundFillColorDefaultBrush"));
    card.BorderBrush(themeBrush(L"CardStrokeColorDefaultBrush"));
    card.BorderThickness(xaml::Thickness{ 1, 1, 1, 1 });
    card.CornerRadius(xaml::CornerRadius{ 4, 4, 4, 4 });
    card.Padding(xaml::Thickness{ 16, 12, 16, 12 });
    card.MinHeight(64);
    card.Child(grid);

    xaml::Automation::AutomationProperties::SetName(card, header);
    return card;
}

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
    xc::TextBlock header;
    header.Text(text);
    header.Style(themeStyle(L"BodyStrongTextBlockStyle"));
    header.Margin(xaml::Thickness{ 0, 16, 0, 0 });
    // Screen readers jump between section headings; the page title is level 1.
    xaml::Automation::AutomationProperties::SetHeadingLevel(header, xaml::Automation::Peers::AutomationHeadingLevel::Level2);
    return header;
}

xaml::FrameworkElement MakeStatusLine(StatusKind kind, winrt::hstring const& text)
{
    xaml::Shapes::Ellipse dot;
    dot.Width(8);
    dot.Height(8);
    dot.VerticalAlignment(xaml::VerticalAlignment::Center);

    xc::TextBlock label;
    label.Style(themeStyle(L"BodyTextBlockStyle"));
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

xc::NumberBox MakeNumberBox(double minimum, double maximum, double value, double smallChange)
{
    xc::NumberBox box;
    box.SpinButtonPlacementMode(xc::NumberBoxSpinButtonPlacementMode::Inline);
    box.Minimum(minimum);
    box.Maximum(maximum);
    box.Value(value);
    box.SmallChange(smallChange);
    // Invalid text is overwritten with the last valid value; an out-of-range value is clamped by the control.
    box.ValidationMode(xc::NumberBoxValidationMode::InvalidInputOverwritten);
    box.Width(120);
    return box;
}

}  // namespace telaviva::host
