// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#pragma once
#include "AddSensorDialog.g.h"
#include "pch.h"
#include "Host/SettingsHost.h"
#include "Platform/SensorSettings.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace winrt::TelaViva::implementation
{
    // Add sensor dialog. It lists the fields of the topics the server publishes, or takes a typed topic and field, and adds
    // the sensor once the type, name, values and availability topic are set. The browse session runs while the dialog is
    // open: it starts in Start and stops on any close.
    struct AddSensorDialog : AddSensorDialogT<AddSensorDialog>
    {
        AddSensorDialog();
        ~AddSensorDialog();

        // Implementation-only: not part of the IDL, reached through get_self. Starts the browse session and the list refresh.
        void Start(telaviva::host::ISettingsHost* host);

    private:
        // One field of a topic from the browse list.
        struct Candidate
        {
            std::string topic;
            std::string field;
            std::string text;
            std::vector<telaviva::SensorKind> kinds;
            std::optional<std::pair<std::string, std::string>> pair;
            std::string availabilityTopic;
            // Monotonic milliseconds of the last message on the topic, when the list carries it.
            std::optional<uint64_t> receivedAtMs;

            // Every field equal. Compared field by field, so a changed value makes the list differ.
            bool sameAs(const Candidate& other) const
            {
                return topic == other.topic && field == other.field && text == other.text && kinds == other.kinds &&
                       pair == other.pair && availabilityTopic == other.availabilityTopic && receivedAtMs == other.receivedAtMs;
            }
        };

        // One row of the topic list. A row is identified by its topic and field; its value text is kept in valueText.
        struct Row
        {
            std::string topic;
            std::string field;
            std::string text;
            winrt::Microsoft::UI::Xaml::Controls::StackPanel item{ nullptr };
            winrt::Microsoft::UI::Xaml::Controls::TextBlock valueText{ nullptr };
        };

        // The texts the dialog suggests for the chosen source.
        struct Suggestion
        {
            std::string name;
            std::string present;
            std::string absent;
            std::string availability;
        };

        // Asks the browse session for its topics. The answer arrives on the UI thread.
        void requestList();
        // Applies one answer. An answer equal to the last one does nothing; otherwise the rows follow the candidates.
        void onList(const telaviva::MqttBrowseSnapshot& snapshot);
        // Shows the listing state: a refusal, a connection error, or that the topics are still being listed.
        void updateListing();
        // Brings the rows in line with the candidates: kept rows stay in place, new ones are inserted at their position, and
        // only a removed or reordered row makes it rebuild every row.
        void syncRows();
        // Rebuilds every row for the search text and the candidates, and keeps the chosen source selected.
        void rebuildList();
        // The candidate indexes that pass the search text, in list order.
        std::vector<std::size_t> visibleCandidates();
        // The row of one candidate, with its value text.
        Row makeRow(const Candidate& candidate);
        // Sets a row's value text when it changed.
        static void setRowText(Row& row, const std::string& text);
        static bool sameRow(const Row& row, const Candidate& candidate);
        // Selects the chosen source's row, or clears the selection when no row is the choice.
        void selectChosen();
        // Chooses the list row at this position.
        void onPick(std::size_t row);
        // Reads the typed topic and field. A valid pair becomes the source; anything else clears the choice.
        void onManualChanged();
        // Makes topic and field the chosen source. A list pick overwrites the suggestions; a typed one only fills the texts
        // the user has not changed.
        void chooseSource(const std::string& topic, const std::string& field, bool fromList);
        void onKindChanged();
        const AddSensorDialog::Candidate* findCandidate(const std::string& topic, const std::string& field) const;
        // Shows the details of the chosen source: the boolean texts, the current value, when it arrived and the Add button state.
        void updateDetails();
        // Refreshes the arrival line of the chosen source, which counts up with the clock. Writes the text only when it changed.
        void updateArrivalText();
        bool isBoolean();
        // The Add button rule: a chosen source, a type it allows, a valid topic, field and availability topic, a name,
        // valid boolean texts for a boolean sensor, and room in the sensor list.
        bool isValid();
        void updateAddEnabled();
        void onAdd(winrt::Microsoft::UI::Xaml::Controls::ContentDialogButtonClickEventArgs const& args);

        telaviva::host::ISettingsHost* host_ = nullptr;
        // Set false when the dialog closes, so a list answer that is still on its way does nothing.
        std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
        winrt::Microsoft::UI::Dispatching::DispatcherQueueTimer timer_{ nullptr };

        // The browse state of the last answer.
        telaviva::MqttConnection state_ = telaviva::MqttConnection::Disabled;
        std::optional<std::string> error_;
        bool truncated_ = false;

        std::vector<Candidate> candidates_;
        // The rows in list order, one per visible candidate.
        std::vector<Row> rows_;

        // The chosen source. hasChoice_ is false until a valid topic and field are chosen.
        bool hasChoice_ = false;
        std::string chosenTopic_;
        std::string chosenField_;
        // The suggestions of the last choice.
        Suggestion suggested_;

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
