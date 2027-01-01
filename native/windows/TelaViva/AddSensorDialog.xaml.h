// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#pragma once
#include "AddSensorDialog.g.h"
#include "pch.h"
#include "Host/SettingsHost.h"
#include "Platform/SensorListFilter.h"
#include "Platform/SensorSettings.h"

#include <atomic>
#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace winrt::TelaViva::implementation
{
    // Add sensor dialog. It lists the entities Home Assistant reports, by name and current value, with a search box and a
    // Show all option; or it takes a typed entity ID. Choosing an entity fills the name, and the sensor kind follows from the
    // entity's domain. The browse session runs while the dialog is open: it starts in Start and stops on any close.
    struct AddSensorDialog : AddSensorDialogT<AddSensorDialog>
    {
        AddSensorDialog();
        ~AddSensorDialog();

        // Implementation-only: not part of the IDL, reached through get_self. Starts the browse session and the list refresh.
        void Start(telaviva::host::ISettingsHost* host);

    private:
        // One entity of the browse list.
        struct Candidate
        {
            std::string entityId;
            std::string name;
            telaviva::SensorKind kind = telaviva::SensorKind::Numeric;
            std::optional<std::string> unit;
            std::string text;
            bool relevant = false;

            // The name the list shows: the friendly name, or the entity ID when the entity has none.
            std::string displayName() const;
            // The value the list shows: the state text with its unit, when there is one.
            std::string valueLine() const;
            // Every field equal, so a changed entity makes the list differ.
            bool sameAs(const Candidate& other) const;
        };

        // One row of the entity list, identified by its entity ID. The texts are kept so a changed value is written only once.
        // item is the row's block: its padding and divider, around the labels and the value.
        struct Row
        {
            std::string entityId;
            std::string name;
            std::string value;
            winrt::Microsoft::UI::Xaml::Controls::Border item{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::TextBlock nameText{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::TextBlock valueText{ nullptr };
        };

        // Asks the browse session for its entities. The answer arrives on the UI thread.
        void requestList();
        // Applies one answer. An answer equal to the last one does nothing.
        void onList(const telaviva::HaBrowseSnapshot& snapshot);
        // Shows the listing state: an error, a disconnected session, a list still being read, or no entity to show.
        void updateListing();
        // Brings the rows in line with the visible candidates and keeps the chosen entity selected. A row that stays visible keeps
        // its XAML; only rows that leave are removed, and only rows that appear are created. A row whose entity stays gets its
        // texts written when they changed.
        void updateRows();
        // Builds every row again, in the order of the visible candidates. Used only when the list order changed.
        void rebuildRows(const std::vector<std::size_t>& visible);
        // The candidate indexes that pass the search and the Show all filter, in list order.
        std::vector<std::size_t> visibleCandidates();
        // The row of one candidate.
        Row makeRow(const Candidate& candidate);
        // Writes a row's name and value when they changed.
        static void setRowText(Row& row, const Candidate& candidate);
        // Selects the chosen entity's row, or clears the selection when no visible row is the choice. The caller suppresses the event.
        void selectChosen();
        // Chooses the list row at this position.
        void onPick(std::size_t row);
        // Reads the typed entity ID. An ID the dialog accepts becomes the choice; anything else clears it.
        void onManualChanged();
        // Makes an entity the chosen one. The name is filled with the entity's name unless the user typed a name of their own.
        void chooseEntity(const std::string& entityId);
        // The candidate with this entity ID, or nullptr when the list does not hold it.
        const Candidate* findCandidate(const std::string& entityId) const;
        // Sizes the list and the body to the window the dialog is shown in.
        void fitToRoot();
        // Sizes the dialog when it opens, and again when the window changes size while it is open.
        void watchRoot();
        void stopWatchingRoot();
        // Shows the details of the chosen entity and updates the Add button.
        void updateDetails();
        // The Add button rule: a chosen entity with a kind, a valid name, and room in the sensor list.
        bool isValid();
        void updateAddEnabled();
        void onAdd(winrt::Microsoft::UI::Xaml::Controls::ContentDialogButtonClickEventArgs const& args);

        telaviva::host::ISettingsHost* host_ = nullptr;
        // Set false when the dialog closes, so a list answer that is still on its way does nothing.
        std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
        winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer timer_{ nullptr };
        // The window the dialog is shown in, and the token of its size handler, so the handler is removed when the dialog closes.
        winrt::Microsoft::UI::Xaml::XamlRoot watchedRoot_{ nullptr };
        winrt::event_token rootChanged_{};

        // The browse state of the last answer.
        telaviva::HaConnection state_ = telaviva::HaConnection::Disabled;
        std::optional<std::string> error_;
        bool truncated_ = false;

        std::vector<Candidate> candidates_;
        // The search keys of candidates_, made when the list changes, so a keystroke does not lowercase the whole list again.
        std::vector<telaviva::SensorSearchEntry> searchEntries_;
        // The rows in list order: one per visible candidate.
        std::vector<Row> rows_;
        bool showAll_ = false;

        // The chosen entity. hasChoice_ is false until a valid entity is chosen.
        bool hasChoice_ = false;
        std::string chosenEntity_;
        telaviva::SensorKind chosenKind_ = telaviva::SensorKind::Numeric;
        // The name the dialog last filled in, so a name the user typed is kept.
        std::string suggestedName_;

        // Set while a control is written in code, so the write does not choose again.
        bool suppress_ = false;
    };
}

namespace winrt::TelaViva::factory_implementation
{
    struct AddSensorDialog : AddSensorDialogT<AddSensorDialog, implementation::AddSensorDialog>
    {
    };
}
