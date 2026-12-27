// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#pragma once
#include "PopupWindow.g.h"
#include "pch.h"
#include "Host/FlyoutState.h"
#include "Platform/PopupFade.h"
#include "Platform/PopupLayout.h"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace winrt::TelaViva::implementation
{
    struct PopupWindow : PopupWindowT<PopupWindow>
    {
        PopupWindow();

        // Implementation-only: called on the UI thread.
        void SetActions(telaviva::host::IFlyoutActions* actions);
        void UpdateState(const telaviva::host::FlyoutState& state);
        // Every show and hide goes through these, so that all paths fade the same way. PrepareShow
        // runs before the window is shown, and StartShow after it is shown and activated.
        void PrepareShow();
        void StartShow();
        // Fades out, then hides. Hides at once when animations are off in Windows.
        void Dismiss();
        // Hides at once and cancels any fade.
        void HideNow();

    private:
        // Measures the header, cards, notice and footer, then sizes the window and card list.
        void Relayout();
        // Both in DIP; converted to pixels with the window DPI.
        void ApplySize(double widthDip, double heightDip);
        // One timer step of the current fade.
        void OnFadeTick();
        // False when the timer cannot run; the caller then applies the end state at once.
        bool StartFadeTimer();
        void StopFadeTimer();
        void SetAlpha(std::uint8_t alpha);
        // Lets clicks reach what is under the flyout while it fades out.
        void SetClickThrough(bool enabled);

        HWND hwnd_{};
        telaviva::host::IFlyoutActions* actions_ = nullptr;
        // Privacy-settings link shown in the camera warning on denial. Created once in the constructor.
        winrt::Windows::Foundation::IInspectable cameraLink_{ nullptr };
        // Monitor id to MonitorCard, kept across updates so cards are reused.
        std::map<std::string, winrt::Windows::Foundation::IInspectable> cards_;
        // Layout inputs at the last Relayout; a snapshot that leaves them unchanged skips the measure.
        std::vector<size_t> layoutKey_;
        telaviva::PopupFade fade_;
        // Runs only during a fade.
        winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer fadeTimer_{ nullptr };
        // A fade out is running.
        bool closing_ = false;
    };
}

namespace winrt::TelaViva::factory_implementation
{
    struct PopupWindow : PopupWindowT<PopupWindow, implementation::PopupWindow>
    {
    };
}
