// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "ThirdPartyNoticesDialog.xaml.h"
#include "Host/Strings.h"
#include "Platform/ThirdPartyNotices.h"

#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Text.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.System.Threading.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#if __has_include("ThirdPartyNoticesDialog.g.cpp")
#include "ThirdPartyNoticesDialog.g.cpp"
#endif

namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;

// One match of the find text, as positions in the document.
struct Match {
    std::int32_t start;
    std::int32_t end;
};

winrt::hstring loc(std::string_view key)
{
    return winrt::hstring{ telaviva::host::Str(key) };
}

// Converts the UTF-8 notices to UTF-16 for the text control. Invalid bytes become replacement characters.
winrt::hstring utf8ToHstring(const std::string& value)
{
    if (value.empty()) {
        return {};
    }
    const int size = MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), nullptr, 0);
    if (size <= 0) {
        return {};
    }
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), static_cast<int>(value.size()), wide.data(), size);
    return winrt::hstring{ wide };
}

// The first match that starts at or after from, searching to the end of the document.
std::optional<Match> firstMatchFrom(winrt::Microsoft::UI::Text::ITextDocument const& document,
                                    winrt::hstring const& query, std::int32_t from)
{
    const std::int32_t limit = winrt::Microsoft::UI::Text::TextConstants::MaxUnitCount();
    auto range = document.GetRange(from, limit);
    // FindText leaves the range on the match and returns its length, or 0 when there is none.
    const std::int32_t length = range.FindText(query, limit, winrt::Microsoft::UI::Text::FindOptions::None);
    if (length <= 0) {
        return std::nullopt;
    }
    const std::int32_t start = range.StartPosition();
    return Match{ start, start + length };
}

}  // namespace

namespace winrt::TelaViva::implementation
{
    ThirdPartyNoticesDialog::ThirdPartyNoticesDialog()
    {
        InitializeComponent();

        alive_ = std::make_shared<bool>(false);
        Title(winrt::box_value(loc("about.thirdParty.title")));
        CloseButtonText(loc("about.thirdParty.close"));
        IntroText().Text(loc("about.thirdParty.intro"));
        FindBox().PlaceholderText(loc("about.thirdParty.findPlaceholder"));
        xaml::Automation::AutomationProperties::SetName(FindBox(), loc("about.thirdParty.find"));
        PreviousButton().Content(winrt::box_value(loc("about.thirdParty.findPrevious")));
        NextButton().Content(winrt::box_value(loc("about.thirdParty.findNext")));
        xaml::Automation::AutomationProperties::SetName(NoticesBox(), loc("about.thirdParty.title"));

        // Opened starts the read. Closed ends this open, so a read that finishes later is not shown.
        Opened([this](auto const&, auto const&) { startLoading(); });
        Closed([this](auto const&, auto const&) {
            if (alive_) {
                *alive_ = false;
            }
        });

        PreviousButton().Click([this](auto const&, auto const&) { find(false); });
        NextButton().Click([this](auto const&, auto const&) { find(true); });
        // Enter in the find box searches forward. Handled, so the dialog does not act on it as the default button.
        FindBox().KeyDown([this](auto const&, xaml::Input::KeyRoutedEventArgs const& args) {
            if (args.Key() == winrt::Windows::System::VirtualKey::Enter) {
                args.Handled(true);
                find(true);
            }
        });

        // Ctrl+F moves the focus to the find box. The accelerator is on the dialog, so it works from any control in it.
        xaml::Input::KeyboardAccelerator accelerator;
        accelerator.Key(winrt::Windows::System::VirtualKey::F);
        accelerator.Modifiers(winrt::Windows::System::VirtualKeyModifiers::Control);
        accelerator.Invoked([this](auto const&, xaml::Input::KeyboardAcceleratorInvokedEventArgs const& args) {
            static_cast<void>(FindBox().Focus(xaml::FocusState::Programmatic));
            args.Handled(true);
        });
        KeyboardAccelerators().Append(accelerator);
    }

    ThirdPartyNoticesDialog::~ThirdPartyNoticesDialog()
    {
        // The posted continuation holds a strong reference, so this normally runs after it has finished.
        // Clearing the flag also covers a read that is still pending when the object goes away.
        if (alive_) {
            *alive_ = false;
        }
    }

    void ThirdPartyNoticesDialog::startLoading()
    {
        alive_ = std::make_shared<bool>(true);

        // While loading: a small ring and a note in place of the box. The find controls wait for the text.
        StatusPanel().Visibility(xaml::Visibility::Visible);
        LoadingRing().Visibility(xaml::Visibility::Visible);
        LoadingRing().IsActive(true);
        StatusText().Text(loc("about.thirdParty.loading"));
        NoticesBorder().Visibility(xaml::Visibility::Collapsed);
        setFindEnabled(false);

        // The file read blocks, so it runs on the thread pool. The strong reference from get_strong() travels
        // with the pool job into the posted continuation, which runs on the UI thread, shows the text only while
        // the dialog is open, and releases the reference there, so the dialog is not destroyed on a pool thread.
        auto alive = alive_;
        auto dispatcher = DispatcherQueue();
        static_cast<void>(winrt::Windows::System::Threading::ThreadPool::RunAsync(
            [alive, dispatcher, owner = get_strong()](auto const&) mutable {
                std::string notices = telaviva::loadNotices();
                static_cast<void>(dispatcher.TryEnqueue([alive, self = std::move(owner), text = std::move(notices)]() {
                    if (*alive) {
                        self->showText(text);
                    }
                }));
            }));
    }

    void ThirdPartyNoticesDialog::showText(const std::string& notices)
    {
        LoadingRing().IsActive(false);
        LoadingRing().Visibility(xaml::Visibility::Collapsed);

        if (notices.empty()) {
            // No notices in this build. The note keeps the secondary color set in the XAML.
            StatusText().Text(loc("about.thirdParty.missing"));
            StatusPanel().Visibility(xaml::Visibility::Visible);
            NoticesBorder().Visibility(xaml::Visibility::Collapsed);
            setFindEnabled(false);
            return;
        }

        // A read-only box rejects programmatic SetText with E_ACCESSDENIED, so the box is made writable
        // only while the text is set and is read-only again right after.
        NoticesBox().IsReadOnly(false);
        try {
            NoticesBox().Document().SetText(winrt::Microsoft::UI::Text::TextSetOptions::None,
                                            utf8ToHstring(notices));
        } catch (const winrt::hresult_error&) {
            NoticesBox().IsReadOnly(true);
            // The text could not be set, so show the same note as for missing notices.
            StatusText().Text(loc("about.thirdParty.missing"));
            StatusPanel().Visibility(xaml::Visibility::Visible);
            NoticesBorder().Visibility(xaml::Visibility::Collapsed);
            setFindEnabled(false);
            return;
        }
        NoticesBox().IsReadOnly(true);
        StatusPanel().Visibility(xaml::Visibility::Collapsed);
        NoticesBorder().Visibility(xaml::Visibility::Visible);
        setFindEnabled(true);
    }

    void ThirdPartyNoticesDialog::setFindEnabled(bool enabled)
    {
        FindBox().IsEnabled(enabled);
        PreviousButton().IsEnabled(enabled);
        NextButton().IsEnabled(enabled);
    }

    void ThirdPartyNoticesDialog::find(bool forward)
    {
        const winrt::hstring query = FindBox().Text();
        if (query.empty()) {
            MatchText().Text(winrt::hstring{});
            return;
        }

        auto document = NoticesBox().Document();
        // The selection is a live range. The cast gives its ITextRange members, which SetRange and ScrollIntoView need.
        auto selection = document.Selection().as<winrt::Microsoft::UI::Text::ITextRange>();
        const std::int32_t selectionStart = selection.StartPosition();
        const std::int32_t selectionEnd = selection.EndPosition();

        std::optional<Match> match;
        if (forward) {
            match = firstMatchFrom(document, query, selectionEnd);
            if (!match) {
                // Wrap around to the top of the text.
                match = firstMatchFrom(document, query, 0);
            }
        } else {
            // The text control searches forward only. Walk the matches and keep the last one that starts before the selection.
            for (auto found = firstMatchFrom(document, query, 0); found && found->start < selectionStart;
                 found = firstMatchFrom(document, query, found->end)) {
                match = found;
            }
            if (!match) {
                // Wrap around to the bottom of the text: the last match in the document.
                for (auto found = firstMatchFrom(document, query, 0); found;
                     found = firstMatchFrom(document, query, found->end)) {
                    match = found;
                }
            }
        }

        if (!match) {
            MatchText().Text(loc("about.thirdParty.noMatch"));
            return;
        }
        MatchText().Text(winrt::hstring{});
        selection.SetRange(match->start, match->end);
        selection.ScrollIntoView(winrt::Microsoft::UI::Text::PointOptions::Start);
    }
}
