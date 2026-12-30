// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "SettingsWindow.xaml.h"
#include "AboutPage.xaml.h"
#include "AdvancedPage.xaml.h"
#include "AutomaticBrightnessPage.xaml.h"
#include "GeneralPage.xaml.h"
#include "KeyboardPage.xaml.h"
#include "ProtectionPage.xaml.h"
#include "SensorsPage.xaml.h"
#include "Host/LineIcon.h"
#include "Host/Strings.h"
#include "Platform/SettingsLayoutRules.h"
#include "microsoft.ui.xaml.window.h"

#include <winrt/Microsoft.UI.h>
#include <winrt/Microsoft.UI.Interop.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <winrt/Microsoft.UI.Xaml.Media.Imaging.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.UI.ViewManagement.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

#if __has_include("SettingsWindow.g.cpp")
#include "SettingsWindow.g.cpp"
#endif

namespace winrt
{
    using namespace Microsoft::UI::Xaml;
}

namespace winrt::TelaViva::implementation
{
    namespace {
        // Sizes in DIP (effective pixels); the default and the minimum are scaled to the target monitor's DPI.
        constexpr int kDefaultWidthDip = 1100;
        constexpr int kDefaultHeightDip = 800;
        constexpr int kMinWidthDip = 760;
        constexpr int kMinHeightDip = 560;

        // Resource 1 of TelaViva.exe is the application icon (TelaViva.rc).
        constexpr WORD kAppIconResourceId = 1;

        // file:/// URI of Assets\AppIcon256.png beside the executable, the same form the About page uses.
        std::wstring appIconUri()
        {
            std::vector<wchar_t> buffer(32768);
            const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
            const std::wstring path(buffer.data(), length);
            const std::wstring folder = path.substr(0, path.find_last_of(L'\\'));

            std::wstring uri = L"file:///";
            for (const wchar_t c : folder + L"\\Assets\\AppIcon256.png") {
                if (c == L'\\') {
                    uri += L'/';
                } else if (c == L' ') {
                    uri += L"%20";
                } else {
                    uri += c;
                }
            }
            return uri;
        }

        HWND windowHandle(winrt::Microsoft::UI::Xaml::Window const& window)
        {
            HWND hwnd{};
            window.as<::IWindowNative>()->get_WindowHandle(&hwnd);
            return hwnd;
        }

        winrt::hstring localized(std::string_view key)
        {
            return winrt::hstring{ telaviva::host::Str(key) };
        }

        // Row content of a navigation item: a line icon beside the localized label. NavigationViewItem.Icon
        // takes only built-in icon types, so the icon is placed in the content. The label is also the item's
        // automation name, so the icon adds nothing to the accessible name.
        void setNavigationItem(winrt::Microsoft::UI::Xaml::Controls::NavigationViewItem const& item, std::wstring_view icon, std::string_view key)
        {
            const winrt::hstring text = localized(key);

            winrt::Microsoft::UI::Xaml::Controls::StackPanel row;
            row.Orientation(winrt::Microsoft::UI::Xaml::Controls::Orientation::Horizontal);
            row.Spacing(16);

            auto iconElement = telaviva::host::MakeLineIcon(icon, 16, 1.4);
            iconElement.VerticalAlignment(winrt::Microsoft::UI::Xaml::VerticalAlignment::Center);
            row.Children().Append(iconElement);

            winrt::Microsoft::UI::Xaml::Controls::TextBlock label;
            label.Text(text);
            label.VerticalAlignment(winrt::Microsoft::UI::Xaml::VerticalAlignment::Center);
            row.Children().Append(label);

            item.Content(row);
            winrt::Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(item, text);
        }
    }

    SettingsWindow::SettingsWindow()
    {
        InitializeComponent();

        // The title bar is part of the content, so the Mica backdrop shows through it, as in Windows Settings.
        ExtendsContentIntoTitleBar(true);
        SetTitleBar(AppTitleBar());
        // The title bar shows the app icon at its fixed 16 DIP size. The icon is optional.
        try {
            winrt::Microsoft::UI::Xaml::Media::Imaging::BitmapImage bitmap;
            bitmap.UriSource(winrt::Windows::Foundation::Uri{ appIconUri() });
            winrt::Microsoft::UI::Xaml::Controls::ImageIconSource icon;
            icon.ImageSource(bitmap);
            AppTitleBar().IconSource(icon);
        }
        catch (const winrt::hresult_error&) {
            // Keep the title bar without an icon.
        }
        // Mica is dropped in high contrast, where the system window color keeps text legible.
        bool highContrast = false;
        try {
            highContrast = winrt::Windows::UI::ViewManagement::AccessibilitySettings{}.HighContrast();
        }
        catch (const winrt::hresult_error&) {
            // Assume the normal theme when the setting cannot be read.
        }
        if (highContrast) {
            SystemBackdrop(nullptr);
        }
        else {
            SystemBackdrop(Microsoft::UI::Xaml::Media::MicaBackdrop{});
        }

        // The default presenter keeps the normal resizable frame and caption buttons.
        auto appWindow = AppWindow();
        appWindow.SetPresenter(winrt::Microsoft::UI::Windowing::AppWindowPresenterKind::Default);
        // The minimum is physical pixels, so it follows the DPI of the monitor the window is on. It is first
        // set in placeOnMonitorOf, once the window is placed. A move between monitors reports a position
        // change, and a DPI change resizes the window, which reports a size change. applyMinimumSize returns
        // early when the minimum is unchanged, so these events cost nothing otherwise.
        appWindow.Changed([this](auto const&, auto const& args) {
            if (args.DidPositionChange() || args.DidSizeChange()) {
                applyMinimumSize();
            }
        });

        // AppWindow.SetIcon takes the IconId from the HICON, which keeps the title bar and taskbar on the app icon.
        if (HICON icon = LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(kAppIconResourceId)))
        {
            appWindow.SetIcon(winrt::Microsoft::UI::GetIconIdFromIcon(icon));
        }

        general_ = winrt::make<winrt::TelaViva::implementation::GeneralPage>();
        protection_ = winrt::make<winrt::TelaViva::implementation::ProtectionPage>();
        keyboard_ = winrt::make<winrt::TelaViva::implementation::KeyboardPage>();
        ambient_ = winrt::make<winrt::TelaViva::implementation::AutomaticBrightnessPage>();
        sensors_ = winrt::make<winrt::TelaViva::implementation::SensorsPage>();
        advanced_ = winrt::make<winrt::TelaViva::implementation::AdvancedPage>();
        about_ =winrt::make<winrt::TelaViva::implementation::AboutPage>();

        // The "Open the Sensors page" links of the Protection and Automatic brightness pages show the Sensors page.
        const auto openSensors = [this] { SelectPage(SettingsPage::Sensors); };
        winrt::get_self<implementation::ProtectionPage>(protection_)->SetOnOpenSensors(openSensors);
        winrt::get_self<implementation::AutomaticBrightnessPage>(ambient_)->SetOnOpenSensors(openSensors);

        Nav().SelectionChanged([this](auto const&, auto const& args)
            {
                const auto item = args.SelectedItem().try_as<winrt::Microsoft::UI::Xaml::Controls::NavigationViewItem>();
                if (!item)
                {
                    return;
                }
                if (item == GeneralItem())
                {
                    Nav().Content(general_);
                }
                else if (item == ProtectionItem())
                {
                    Nav().Content(protection_);
                }
                else if (item == KeyboardItem())
                {
                    Nav().Content(keyboard_);
                }
                else if (item == AmbientItem())
                {
                    Nav().Content(ambient_);
                }
                else if (item == SensorsItem())
                {
                    Nav().Content(sensors_);
                }
                else if (item == AdvancedItem())
                {
                    Nav().Content(advanced_);
                }
                else if (item == AboutItem())
                {
                    Nav().Content(about_);
                }
            });

        // Closing the window ends an open sensor point session and an active calibration, which restore the monitor levels.
        Closed([this](auto const&, auto const&)
            {
                winrt::get_self<implementation::AutomaticBrightnessPage>(ambient_)->EndSensorPoint();
                winrt::get_self<implementation::AutomaticBrightnessPage>(ambient_)->EndCalibration(telaviva::CalibrationEndReason::WindowClosed);
            });

        RefreshStrings();
        Nav().SelectedItem(GeneralItem());
    }

    void SettingsWindow::SetHost(telaviva::host::ISettingsHost* host)
    {
        winrt::get_self<implementation::GeneralPage>(general_)->SetHost(host);
        winrt::get_self<implementation::ProtectionPage>(protection_)->SetHost(host);
        winrt::get_self<implementation::KeyboardPage>(keyboard_)->SetHost(host);
        winrt::get_self<implementation::AutomaticBrightnessPage>(ambient_)->SetHost(host);
        winrt::get_self<implementation::SensorsPage>(sensors_)->SetHost(host);
        winrt::get_self<implementation::AdvancedPage>(advanced_)->SetHost(host);
        winrt::get_self<implementation::AboutPage>(about_)->SetHost(host);
    }

    void SettingsWindow::SetOnLanguageChanged(std::function<void()> callback)
    {
        winrt::get_self<implementation::GeneralPage>(general_)->SetOnLanguageChanged(std::move(callback));
    }

    void SettingsWindow::RefreshStrings()
    {
        const winrt::hstring title = localized("settings.title");
        Title(title);
        AppTitleBar().Title(title);
        winrt::Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(Nav(), title);

        setNavigationItem(GeneralItem(), L"gear", "settings.tab.general");
        setNavigationItem(ProtectionItem(), L"shield", "settings.tab.protection");
        setNavigationItem(KeyboardItem(), L"keyboard", "settings.tab.keyboard");
        setNavigationItem(AmbientItem(), L"sun", "settings.tab.ambient");
        setNavigationItem(SensorsItem(), L"antenna", "settings.tab.sensors");
        setNavigationItem(AdvancedItem(), L"chip", "settings.tab.advanced");
        setNavigationItem(AboutItem(), L"info", "settings.tab.about");

        winrt::get_self<implementation::GeneralPage>(general_)->RefreshStrings();
        winrt::get_self<implementation::ProtectionPage>(protection_)->RefreshStrings();
        winrt::get_self<implementation::KeyboardPage>(keyboard_)->RefreshStrings();
        winrt::get_self<implementation::AutomaticBrightnessPage>(ambient_)->RefreshStrings();
        winrt::get_self<implementation::SensorsPage>(sensors_)->RefreshStrings();
        winrt::get_self<implementation::AdvancedPage>(advanced_)->RefreshStrings();
        winrt::get_self<implementation::AboutPage>(about_)->RefreshStrings();
    }

    void SettingsWindow::SelectPage(SettingsPage page)
    {
        winrt::Microsoft::UI::Xaml::Controls::NavigationViewItem target{ nullptr };
        switch (page)
        {
        case SettingsPage::General: target = GeneralItem(); break;
        case SettingsPage::Protection: target = ProtectionItem(); break;
        case SettingsPage::Keyboard: target = KeyboardItem(); break;
        case SettingsPage::Ambient: target = AmbientItem(); break;
        case SettingsPage::Sensors: target = SensorsItem(); break;
        case SettingsPage::Advanced: target = AdvancedItem(); break;
        case SettingsPage::About: target = AboutItem(); break;
        }

        const auto selected = Nav().SelectedItem().try_as<winrt::Microsoft::UI::Xaml::Controls::NavigationViewItem>();
        if (selected == target)
        {
            return;
        }
        Nav().SelectedItem(target);
    }

    void SettingsWindow::ShowOnMonitorOf(RECT anchorRect)
    {
        placeOnMonitorOf(anchorRect, true);
    }

    void SettingsWindow::CenterOnMonitorOf(RECT anchorRect)
    {
        placeOnMonitorOf(anchorRect, false);
    }

    void SettingsWindow::placeOnMonitorOf(RECT anchorRect, bool resetSize)
    {
        Window window = *this;
        const HWND hwnd = windowHandle(window);

        MONITORINFO info{ sizeof(info) };
        GetMonitorInfoW(MonitorFromRect(&anchorRect, MONITOR_DEFAULTTONEAREST), &info);
        const RECT& work = info.rcWork;

        // Move onto the target monitor first, so GetDpiForWindow reports that monitor's scale.
        auto appWindow = AppWindow();
        appWindow.Move(winrt::Windows::Graphics::PointInt32{ work.left, work.top });
        const int dpi = static_cast<int>(GetDpiForWindow(hwnd));

        const int workWidth = work.right - work.left;
        const int workHeight = work.bottom - work.top;
        // A re-open keeps the size the user gave the window, so only its position changes.
        int width = MulDiv(kDefaultWidthDip, dpi, 96);
        int height = MulDiv(kDefaultHeightDip, dpi, 96);
        if (!resetSize) {
            const auto current = appWindow.Size();
            width = current.Width;
            height = current.Height;
        }
        width = std::min(width, workWidth);
        height = std::min(height, workHeight);
        const int left = work.left + (workWidth - width) / 2;
        const int top = work.top + (workHeight - height) / 2;
        appWindow.MoveAndResize(winrt::Windows::Graphics::RectInt32{ left, top, width, height });
        applyMinimumSize();
    }

    void SettingsWindow::applyMinimumSize()
    {
        Window window = *this;
        const HWND hwnd = windowHandle(window);

        MONITORINFO info{ sizeof(info) };
        GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &info);
        const RECT& work = info.rcWork;
        const int workWidth = work.right - work.left;
        const int workHeight = work.bottom - work.top;

        // GetDpiForWindow returns 0 for a dead handle; scaledMinimumSize counts that as 96.
        const telaviva::PixelSize minimum = telaviva::scaledMinimumSize(
            kMinWidthDip, kMinHeightDip, GetDpiForWindow(hwnd), workWidth, workHeight);
        if (minimum.width == minimumSize_.width && minimum.height == minimumSize_.height) {
            return;
        }
        minimumSize_ = minimum;

        if (auto presenter = AppWindow().Presenter().try_as<winrt::Microsoft::UI::Windowing::OverlappedPresenter>())
        {
            presenter.PreferredMinimumWidth(winrt::Windows::Foundation::IReference<int32_t>{ minimum.width });
            presenter.PreferredMinimumHeight(winrt::Windows::Foundation::IReference<int32_t>{ minimum.height });
        }
    }
}
