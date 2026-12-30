#include "pch.h"
#include "Host/LineIcon.h"

#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Automation.Peers.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Markup.h>

#include <locale>
#include <sstream>
#include <string>
#include <string_view>

namespace telaviva::host {

namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;
namespace xc = winrt::Microsoft::UI::Xaml::Controls;

struct IconData
{
    std::wstring_view name;
    std::wstring_view data;
};

// Path data of each icon, in the XAML path mini-language on a 24 x 24 grid. The names are the keys that
// callers pass to MakeLineIcon.
constexpr IconData icons[] = {
    { L"gear", LR"(M9,12 A3,3 0 1 1 15,12 A3,3 0 1 1 9,12 Z M12 2.5l1.6 2.6 3-.7.7 3 2.6 1.6-1.4 2.8 1.4 2.8-2.6 1.6-.7 3-3-.7L12 21.5l-1.6-2.6-3 .7-.7-3-2.6-1.6 1.4-2.8-1.4-2.8 2.6-1.6.7-3 3 .7z)" },
    { L"keyboard", LR"(M5,6 H19 A2.5,2.5 0 0 1 21.5,8.5 V15.5 A2.5,2.5 0 0 1 19,18 H5 A2.5,2.5 0 0 1 2.5,15.5 V8.5 A2.5,2.5 0 0 1 5,6 Z M6 10h.01M9.5 10h.01M13 10h.01M16.5 10h.01M7.5 14h9)" },
    { L"sun", LR"(M8,12 A4,4 0 1 1 16,12 A4,4 0 1 1 8,12 Z M12 2.5v2M12 19.5v2M2.5 12h2M19.5 12h2M5.3 5.3l1.4 1.4M17.3 17.3l1.4 1.4M5.3 18.7l1.4-1.4M17.3 6.7l1.4-1.4)" },
    { L"chip", LR"(M8.5,6.5 H15.5 A2,2 0 0 1 17.5,8.5 V15.5 A2,2 0 0 1 15.5,17.5 H8.5 A2,2 0 0 1 6.5,15.5 V8.5 A2,2 0 0 1 8.5,6.5 Z M10 2.5v4M14 2.5v4M10 17.5v4M14 17.5v4M2.5 10h4M2.5 14h4M17.5 10h4M17.5 14h4)" },
    { L"info", LR"(M3,12 A9,9 0 1 1 21,12 A9,9 0 1 1 3,12 Z M12 11v6M12 7.5h.01)" },
    { L"speaker", LR"(M4 9.5h3.5L12 5.5v13l-4.5-4H4z M15.5 9a4.2 4.2 0 0 1 0 6)" },
    { L"speaker-muted", LR"(M4 9.5h3.5L12 5.5v13l-4.5-4H4z M16 9.5l5 5M21 9.5l-5 5)" },
    { L"refresh", LR"(M19.5 12a7.5 7.5 0 1 1-2.2-5.3 M19.5 4.5v4h-4)" },
    { L"laptop", LR"(M6,5 H18 A1.5,1.5 0 0 1 19.5,6.5 V13.5 A1.5,1.5 0 0 1 18,15 H6 A1.5,1.5 0 0 1 4.5,13.5 V6.5 A1.5,1.5 0 0 1 6,5 Z M2.5 18.5h19)" },
    { L"shield", LR"(M12 3l7 2.8v5.4c0 4.4-2.9 7.9-7 9.8-4.1-1.9-7-5.4-7-9.8V5.8z)" },
    { L"monitor", LR"(M4.5,4 H19.5 A2,2 0 0 1 21.5,6 V14.5 A2,2 0 0 1 19.5,16.5 H4.5 A2,2 0 0 1 2.5,14.5 V6 A2,2 0 0 1 4.5,4 Z M12 16.5v3.5M8 20h8)" },
    { L"power", LR"(M12 3v8 M6.6 6.8a7.5 7.5 0 1 0 10.8 0)" },
    { L"lock", LR"(M7,10.5 H17 A2,2 0 0 1 19,12.5 V18.5 A2,2 0 0 1 17,20.5 H7 A2,2 0 0 1 5,18.5 V12.5 A2,2 0 0 1 7,10.5 Z M8 10.5V7.5a4 4 0 0 1 8 0v3)" },
    { L"camera", LR"(M4.5,6.5 H13.5 A2,2 0 0 1 15.5,8.5 V15.5 A2,2 0 0 1 13.5,17.5 H4.5 A2,2 0 0 1 2.5,15.5 V8.5 A2,2 0 0 1 4.5,6.5 Z M15.5 10.5l6-3v9l-6-3)" },
    { L"globe", LR"(M3,12 A9,9 0 1 1 21,12 A9,9 0 1 1 3,12 Z M3 12h18M12 3c2.5 2.6 3.8 5.6 3.8 9s-1.3 6.4-3.8 9c-2.5-2.6-3.8-5.6-3.8-9S9.5 5.6 12 3z)" },
    { L"rocket", LR"(M12 3c3 2 5 5.5 5 9.5L15 17H9l-2-4.5C7 8.5 9 5 12 3z M10.2,10 A1.8,1.8 0 1 1 13.8,10 A1.8,1.8 0 1 1 10.2,10 Z M9 17l-1.5 3.5M15 17l1.5 3.5)" },
    { L"face", LR"(M3,12 A9,9 0 1 1 21,12 A9,9 0 1 1 3,12 Z M9 10h.01M15 10h.01M8.5 14.5c1.9 2 5.1 2 7 0)" },
    { L"monitor-moon", LR"(M5,4 H19 A2,2 0 0 1 21,6 V14.5 A2,2 0 0 1 19,16.5 H5 A2,2 0 0 1 3,14.5 V6 A2,2 0 0 1 5,4 Z M8 20h8M14.5 7.5a3.5 3.5 0 1 0 0 5.5 3 3 0 0 1 0-5.5z)" },
    { L"battery", LR"(M4.5,7 H17.5 A2,2 0 0 1 19.5,9 V15 A2,2 0 0 1 17.5,17 H4.5 A2,2 0 0 1 2.5,15 V9 A2,2 0 0 1 4.5,7 Z M21.5 10.5v3M5.5 10v4)" },
    { L"timer", LR"(M4,13 A8,8 0 1 1 20,13 A8,8 0 1 1 4,13 Z M12 9v4l2.5 2.5M9.5 2.5h5)" },
    { L"eye", LR"(M2.5 12S6 5.5 12 5.5 21.5 12 21.5 12 18 18.5 12 18.5 2.5 12 2.5 12z M9,12 A3,3 0 1 1 15,12 A3,3 0 1 1 9,12 Z)" },
    { L"coffee", LR"(M4 9h13v5a5 5 0 0 1-5 5H9a5 5 0 0 1-5-5z M17 10h1.5a2.5 2.5 0 0 1 0 5H17M8 3.5v2.5M12 3.5v2.5)" },
    { L"update", LR"(M20 12a8 8 0 1 1-2.3-5.6 M20 4.5v4h-4 M12 8.5v4l2.5 1.5)" },
    { L"link", LR"(M10 14a4 4 0 0 0 5.7 0l3.3-3.3a4 4 0 0 0-5.7-5.7L12 6.3 M14 10a4 4 0 0 0-5.7 0L5 13.3a4 4 0 0 0 5.7 5.7l1.3-1.3)" },
    { L"code", LR"(M8.5 7L3.5 12l5 5M15.5 7l5 5-5 5)" },
    { L"warning", LR"(M12 3.5l9.5 16.5h-19z M12 10v4.5M12 17.5h.01)" },
    { L"close", LR"(M6 6l12 12M18 6L6 18)" },
    { L"chevron-right", LR"(M9 6l6 6-6 6)" },
    { L"chevron-down", LR"(M7 10l5 5 5-5)" },
    { L"chevron-up", LR"(M7 14l5-5 5 5)" },
    { L"antenna", LR"(M12 11h.01M12 11v10M8.5 21h7M9.17 8.17A4 4 0 0 0 9.17 13.83M14.83 8.17A4 4 0 0 1 14.83 13.83M6.7 5.7A7.5 7.5 0 0 0 6.7 16.3M17.3 5.7A7.5 7.5 0 0 1 17.3 16.3)" },
};

// Returns the path data of the named icon, or an empty view when the name is unknown.
std::wstring_view findIcon(std::wstring_view name)
{
    for (auto const& icon : icons)
    {
        if (icon.name == name)
        {
            return icon.data;
        }
    }
    return {};
}

// Escapes text for use inside a double-quoted XML attribute value.
std::wstring escapeAttribute(std::wstring_view text)
{
    std::wstring escaped;
    escaped.reserve(text.size());
    for (wchar_t character : text)
    {
        if (character == L'&')
        {
            escaped += L"&amp;";
        }
        else if (character == L'<')
        {
            escaped += L"&lt;";
        }
        else if (character == L'>')
        {
            escaped += L"&gt;";
        }
        else if (character == L'"')
        {
            escaped += L"&quot;";
        }
        else
        {
            escaped += character;
        }
    }
    return escaped;
}

// Body of the app mark on an 824 x 824 canvas. The SVG viewBox is "100 100 824 824", so every SVG coordinate
// is shifted by -100 on both axes: a shape at x=242 y=304 sits at Canvas.Left=142 Canvas.Top=204.
constexpr std::wstring_view kAppMarkCanvas = LR"(<Canvas Width="824" Height="824">
<Rectangle Canvas.Left="0" Canvas.Top="0" Width="824" Height="824" RadiusX="185" RadiusY="185" Fill="#141418" />
<Rectangle Canvas.Left="142" Canvas.Top="204" Width="540" Height="350" RadiusX="64" RadiusY="64">
<Rectangle.Fill>
<LinearGradientBrush StartPoint="0,0" EndPoint="1,1">
<GradientStop Color="#FFB224" Offset="0" />
<GradientStop Color="#FF4D6A" Offset="0.5" />
<GradientStop Color="#7B3FF2" Offset="1" />
</LinearGradientBrush>
</Rectangle.Fill>
</Rectangle>
<Ellipse Canvas.Left="358" Canvas.Top="325" Width="108" Height="108" Fill="#FFFFFF" />
<Rectangle Canvas.Left="388" Canvas.Top="544" Width="48" Height="76" Fill="#E9E9EF" />
<Rectangle Canvas.Left="296" Canvas.Top="610" Width="232" Height="30" RadiusX="15" RadiusY="15" Fill="#E9E9EF" />
</Canvas>)";

}  // namespace

xaml::FrameworkElement MakeLineIcon(std::wstring_view name, double size, double strokeWidth)
{
    auto data = findIcon(name);
    if (data.empty())
    {
        // An unknown or empty name gives a blank box of the same size, so the row keeps its icon column.
        xc::Border blank;
        blank.Width(size);
        blank.Height(size);
        xaml::Automation::AutomationProperties::SetAccessibilityView(
            blank, xaml::Automation::Peers::AccessibilityView::Raw);
        return blank;
    }

    // Numbers are written with the classic locale, so the decimal separator is always a dot.
    std::wostringstream markup;
    markup.imbue(std::locale::classic());
    markup << LR"(<Viewbox xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" Width=")" << size
        << LR"(" Height=")" << size
        << LR"(" Stretch="Uniform" HorizontalAlignment="Center" VerticalAlignment="Center" IsHitTestVisible="False">)"
        << LR"(<Canvas Width="24" Height="24"><Path Data=")" << escapeAttribute(data)
        << LR"(" Stroke="{ThemeResource TextFillColorPrimaryBrush}" StrokeThickness=")" << strokeWidth
        << LR"(" StrokeStartLineCap="Round" StrokeEndLineCap="Round" StrokeLineJoin="Round" />)"
        << LR"(</Canvas></Viewbox>)";

    auto loaded = xaml::Markup::XamlReader::Load(winrt::hstring{ markup.str() });
    auto icon = loaded.as<xaml::FrameworkElement>();
    xaml::Automation::AutomationProperties::SetAccessibilityView(icon, xaml::Automation::Peers::AccessibilityView::Raw);
    return icon;
}

xaml::FrameworkElement MakeAppMark(double size)
{
    // Numbers are written with the classic locale, so the decimal separator is always a dot.
    std::wostringstream markup;
    markup.imbue(std::locale::classic());
    markup << LR"(<Viewbox xmlns="http://schemas.microsoft.com/winfx/2006/xaml/presentation" Width=")" << size
        << LR"(" Height=")" << size
        << LR"(" Stretch="Uniform" HorizontalAlignment="Center" VerticalAlignment="Center" IsHitTestVisible="False">)"
        << kAppMarkCanvas
        << LR"(</Viewbox>)";

    auto loaded = xaml::Markup::XamlReader::Load(winrt::hstring{ markup.str() });
    auto mark = loaded.as<xaml::FrameworkElement>();
    xaml::Automation::AutomationProperties::SetAccessibilityView(mark, xaml::Automation::Peers::AccessibilityView::Raw);
    return mark;
}

}  // namespace telaviva::host
