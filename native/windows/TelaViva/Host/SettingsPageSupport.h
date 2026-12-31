// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#pragma once
#include "pch.h"
#include "Host/SettingsHost.h"
#include "Platform/SettingsModel.h"

#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Windows.Globalization.NumberFormatting.h>

#include <functional>
#include <string>
#include <string_view>

namespace telaviva::host {

// Picker order: system (auto), English (US), Portuguese (Brazil). The core takes these values.
inline constexpr const char* kLocales[] = { "auto", "en-US", "pt-BR" };
inline constexpr int kLocaleCount = 3;

// Index of a stored locale in kLocales. Empty before the first snapshot, and any unknown value, gives the system choice (0).
int indexOfLocale(std::string_view locale);

// A decimal formatter for a NumberBox in the app language. localeIndex is an index of kLocales, where 0 is the system choice.
// Values are rounded to the increment and shown with no more digits than that needs; grouped adds the thousands separators.
// A formatting failure never throws: the caller gets a plain formatter, or none when even that cannot be built.
winrt::Windows::Globalization::NumberFormatting::INumberFormatter2 numberFormatterFor(int localeIndex, bool grouped, double increment);

// The string for a Str() key, as an hstring.
winrt::hstring loc(std::string_view key);

// UTF-8 text as an hstring. Empty text, or text that does not convert, gives an empty hstring.
winrt::hstring utf8(std::string_view text);

// Replaces the first placeholder in text, such as {0} or {version}, with value. Text without the placeholder is returned unchanged.
std::wstring fillPlaceholder(std::wstring text, const std::wstring& placeholder, const std::wstring& value);

// Switch with empty On and Off text; the row header already names the setting.
winrt::Microsoft::UI::Xaml::Controls::ToggleSwitch makeSwitch(bool on, winrt::hstring const& name);

// Applies one change to a fresh draft of the current settings and submits the full payload. Does nothing when host is null.
void editSettings(ISettingsHost* host, const std::function<void(telaviva::SettingsDraft&)>& change);

}  // namespace telaviva::host
