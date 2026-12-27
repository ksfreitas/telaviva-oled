#pragma once
// The Windows "Animation effects" setting, read by every surface that fades.
#include <winrt/Windows.UI.ViewManagement.h>

namespace telaviva::host {

// Read at each use, so a change applies to the next transition. True when the setting cannot be read.
inline bool animationsEnabled()
{
    try {
        return winrt::Windows::UI::ViewManagement::UISettings{}.AnimationsEnabled();
    }
    catch (const winrt::hresult_error&) {
        return true;
    }
}

}  // namespace telaviva::host
