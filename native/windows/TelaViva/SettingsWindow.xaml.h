// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#pragma once
#include "SettingsWindow.g.h"
#include "pch.h"
#include <winrt/TelaViva.h>

#include "Host/SettingsHost.h"
#include "Platform/SettingsLayoutRules.h"

#include <functional>

namespace winrt::TelaViva::implementation
{
    // Pages that SelectPage can show; App uses it to open Settings on a given page.
    enum class SettingsPage { General, Protection, Keyboard, Ambient, Sensors, Advanced, About };

    struct SettingsWindow : SettingsWindowT<SettingsWindow>
    {
        SettingsWindow();

        // Implementation-only: called on the UI thread.
        void SetHost(telaviva::host::ISettingsHost* host);
        // Re-applies the window title, nav labels and every page text from Str().
        void RefreshStrings();
        // Implementation-only: selects the page's nav item; no-op if it is already selected.
        void SelectPage(SettingsPage page);
        // Forwarded to the General page, which raises it after a language change.
        void SetOnLanguageChanged(std::function<void()> callback);
        // Sizes the window at the default size and centers it on the monitor holding anchorRect.
        void ShowOnMonitorOf(RECT anchorRect);
        // Centers the window on the monitor holding anchorRect, keeping the size the user gave it.
        // anchorRect is the tray icon rect (or the cursor when that is unavailable).
        void CenterOnMonitorOf(RECT anchorRect);

    private:
        void placeOnMonitorOf(RECT anchorRect, bool resetSize);
        // Sets the minimum size for the monitor the window is on. It never moves or resizes the window.
        void applyMinimumSize();

        winrt::TelaViva::GeneralPage general_{ nullptr };
        winrt::TelaViva::ProtectionPage protection_{ nullptr };
        winrt::TelaViva::KeyboardPage keyboard_{ nullptr };
        winrt::TelaViva::AutomaticBrightnessPage ambient_{ nullptr };
        winrt::TelaViva::SensorsPage sensors_{ nullptr };
        winrt::TelaViva::AdvancedPage advanced_{ nullptr };
        winrt::TelaViva::AboutPage about_{ nullptr };
        // The minimum last set on the presenter, so it is set again only when the DPI or work area changes.
        telaviva::PixelSize minimumSize_{};
    };
}

namespace winrt::TelaViva::factory_implementation
{
    struct SettingsWindow : SettingsWindowT<SettingsWindow, implementation::SettingsWindow>
    {
    };
}
