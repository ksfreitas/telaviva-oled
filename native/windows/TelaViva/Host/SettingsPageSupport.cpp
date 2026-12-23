// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "Host/SettingsPageSupport.h"
#include "Host/Strings.h"

#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>

#include <cstddef>
#include <string>
#include <string_view>

namespace telaviva::host {

namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;
namespace xc = winrt::Microsoft::UI::Xaml::Controls;

}  // namespace

int indexOfLocale(std::string_view locale)
{
    for (int i = 0; i < kLocaleCount; ++i) {
        if (locale == kLocales[i]) {
            return i;
        }
    }
    // Empty before the first snapshot, and any unknown value, shows the system choice.
    return 0;
}

winrt::hstring loc(std::string_view key)
{
    return winrt::hstring{ telaviva::host::Str(key) };
}

winrt::hstring utf8(std::string_view text)
{
    if (text.empty()) {
        return {};
    }
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    if (size <= 0) {
        return {};
    }
    std::wstring out(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), size);
    return winrt::hstring{ out };
}

std::wstring fillPlaceholder(std::wstring text, const std::wstring& placeholder, const std::wstring& value)
{
    const std::size_t at = text.find(placeholder);
    if (at != std::wstring::npos) {
        text.replace(at, placeholder.size(), value);
    }
    return text;
}

// Switch with empty On and Off text; the row header already names the setting.
xc::ToggleSwitch makeSwitch(bool on, winrt::hstring const& name)
{
    xc::ToggleSwitch toggle;
    toggle.OnContent(winrt::box_value(winrt::hstring{}));
    toggle.OffContent(winrt::box_value(winrt::hstring{}));
    toggle.IsOn(on);
    xaml::Automation::AutomationProperties::SetName(toggle, name);
    return toggle;
}

void editSettings(ISettingsHost* host, const std::function<void(telaviva::SettingsDraft&)>& change)
{
    if (!host) {
        return;
    }
    auto draft = telaviva::draftFromSnapshotSettings(host->currentSettings());
    change(draft);
    host->submit(telaviva::buildSettingsPayload(draft));
}

}  // namespace telaviva::host
