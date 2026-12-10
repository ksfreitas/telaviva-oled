#pragma once
#include "pch.h"

#include <winrt/Microsoft.UI.Xaml.h>

#include <string_view>

namespace telaviva::host {

// Line icon from the design board: a 24 x 24 grid drawn with round-capped strokes in the primary text color
// (follows light, dark and high contrast). name is one of the keys in LineIcon.cpp; an unknown name or an
// empty one gives an empty element of the same size, so a row keeps its icon column. size is in DIP.
// The element is not in the accessibility tree (Raw view).
winrt::Microsoft::UI::Xaml::FrameworkElement MakeLineIcon(std::wstring_view name, double size, double strokeWidth = 1.5);

// App mark from the design board: a vector tile drawn on the 824 x 824 viewBox "100 100 824 824" of the SVG
// (a near-black rounded square with a gradient card, a white lens and a stand). It uses fixed colors, so it
// does not follow the theme. size is in DIP. The element is not in the accessibility tree (Raw view).
winrt::Microsoft::UI::Xaml::FrameworkElement MakeAppMark(double size);

}  // namespace telaviva::host
