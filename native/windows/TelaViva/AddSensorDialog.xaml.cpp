// Copyright (c) Microsoft Corporation.
// Licensed under the MIT License.

#include "pch.h"
#include "AddSensorDialog.xaml.h"
#include "Host/SensorPageSupport.h"
#include "Host/SettingsPageSupport.h"
#include "Host/Strings.h"
#include "Platform/SensorSettings.h"
#include "Platform/SettingsModel.h"

#include <winrt/Microsoft.UI.Dispatching.h>
#include <winrt/Microsoft.UI.Xaml.Automation.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <initializer_list>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#if __has_include("AddSensorDialog.g.cpp")
#include "AddSensorDialog.g.cpp"
#endif

namespace {

namespace xaml = winrt::Microsoft::UI::Xaml;
namespace xc = winrt::Microsoft::UI::Xaml::Controls;

using telaviva::host::loc;
using telaviva::host::utf8;

// The browse list is read once a second, as the Sensors page refreshes its values.
constexpr std::int64_t kListIntervalTicks = 10'000'000;
// The most sensors the core keeps in one list. addSensor applies the same limit.
constexpr std::size_t kMaxSensors = 32;
// Indexes of the type list: the numeric type first, then the boolean one.
constexpr int kTypeNumber = 0;
constexpr int kTypeBoolean = 1;

std::wstring wide(const winrt::hstring& text)
{
    return std::wstring(text.c_str(), text.size());
}

std::string textOf(const xc::TextBox& box)
{
    return winrt::to_string(box.Text());
}

// ASCII lowercase, for the search. Bytes of multi-byte UTF-8 sequences are left as they are.
std::string lowered(std::string text)
{
    for (char& c : text) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return text;
}

bool containsText(const std::string& haystack, const std::string& needle)
{
    return haystack.find(needle) != std::string::npos;
}

bool hasKind(const std::vector<telaviva::SensorKind>& kinds, telaviva::SensorKind kind)
{
    return std::find(kinds.begin(), kinds.end(), kind) != kinds.end();
}

xaml::Visibility visibilityOf(bool shown)
{
    return shown ? xaml::Visibility::Visible : xaml::Visibility::Collapsed;
}

xaml::Style captionStyle()
{
    return xaml::Application::Current().Resources().Lookup(winrt::box_value(winrt::hstring{ L"CaptionTextBlockStyle" })).as<xaml::Style>();
}

// Sets a text box from a suggestion. A text the user changed is kept, unless force is set by a new list choice.
// Empty text, or text that still equals the previous suggestion, takes the new one.
void applySuggestion(const xc::TextBox& box, const std::string& previous, const std::string& next, bool force)
{
    const std::string current = textOf(box);
    if (force || current.empty() || current == previous) {
        box.Text(utf8(next));
    }
}

void setTypeEnabled(const xc::ComboBox& box, int index, bool enabled)
{
    box.Items().GetAt(static_cast<std::uint32_t>(index)).as<xc::ComboBoxItem>().IsEnabled(enabled);
}

void showListing(const xc::InfoBar& bar, xc::InfoBarSeverity severity, std::string_view key)
{
    bar.Severity(severity);
    bar.Message(loc(key));
    bar.IsOpen(true);
}

}  // namespace

namespace winrt::TelaViva::implementation
{
    AddSensorDialog::AddSensorDialog()
    {
        InitializeComponent();
    }

    AddSensorDialog::~AddSensorDialog()
    {
        // A list answer that is still on its way to the UI thread checks this flag and does nothing.
        alive_->store(false);
    }

    void AddSensorDialog::Start(telaviva::host::ISettingsHost* host)
    {
        host_ = host;
        if (!host_) {
            return;
        }
        Title(winrt::box_value(loc("sensors.add.title")));
        PrimaryButtonText(loc("sensors.add.confirm"));
        CloseButtonText(loc("sensors.cancel"));
        IsPrimaryButtonEnabled(false);

        // Texts and headers. Every control gets its label from its header or placeholder, and the list and search get names too.
        SearchBox().PlaceholderText(loc("sensors.add.search"));
        winrt::Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(SearchBox(), loc("sensors.add.search"));
        winrt::Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(TopicList(), loc("sensors.add.topics"));
        TruncatedText().Text(loc("sensors.add.truncated"));
        ManualButton().Content(winrt::box_value(loc("sensors.add.typeTopic")));
        TopicBox().Header(winrt::box_value(loc("sensors.add.topic")));
        FieldBox().Header(winrt::box_value(loc("sensors.add.field")));
        TypeBox().Header(winrt::box_value(loc("sensors.add.type")));
        xc::ComboBoxItem numberItem;
        numberItem.Content(winrt::box_value(loc("sensors.kind.number")));
        TypeBox().Items().Append(numberItem);
        xc::ComboBoxItem booleanItem;
        booleanItem.Content(winrt::box_value(loc("sensors.kind.boolean")));
        TypeBox().Items().Append(booleanItem);
        NameBox().Header(winrt::box_value(loc("sensors.add.name")));
        PresentBox().Header(winrt::box_value(loc("sensors.add.present")));
        AbsentBox().Header(winrt::box_value(loc("sensors.add.absent")));
        AvailabilityBox().Header(winrt::box_value(loc("sensors.add.availability")));

        ManualButton().Click([this](auto const&, auto const&) {
            ManualPanel().Visibility(xaml::Visibility::Visible);
            ManualButton().Visibility(xaml::Visibility::Collapsed);
            TopicBox().Focus(xaml::FocusState::Programmatic);
        });
        SearchBox().TextChanged([this](auto const&, auto const&) {
            if (!suppress_) {
                rebuildList();
            }
        });
        TopicList().SelectionChanged([this](auto const&, auto const&) {
            if (suppress_) {
                return;
            }
            const int row = TopicList().SelectedIndex();
            if (row >= 0 && static_cast<std::size_t>(row) < rows_.size()) {
                onPick(static_cast<std::size_t>(row));
            }
        });
        TopicBox().TextChanged([this](auto const&, auto const&) { onManualChanged(); });
        FieldBox().TextChanged([this](auto const&, auto const&) { onManualChanged(); });
        TypeBox().SelectionChanged([this](auto const&, auto const&) {
            if (!suppress_) {
                onKindChanged();
            }
        });
        for (const xc::TextBox& box : { NameBox(), PresentBox(), AbsentBox(), AvailabilityBox() }) {
            box.TextChanged([this](auto const&, auto const&) {
                if (!suppress_) {
                    updateAddEnabled();
                }
            });
        }

        // Add saves the sensor and sends the list. A check that fails here cancels the close, so the dialog stays open.
        PrimaryButtonClick([this](xc::ContentDialog const&, xc::ContentDialogButtonClickEventArgs const& args) {
            onAdd(args);
        });
        // Cancel, Escape and a system close all land here: the refresh stops and so does the browse session.
        Closed([this](auto const&, auto const&) {
            if (timer_) {
                timer_.Stop();
            }
            alive_->store(false);
            if (host_) {
                host_->stopSensorBrowse();
            }
        });

        host_->startSensorBrowse(host_->latestSnapshot().settings.sensors.server);
        timer_ = DispatcherQueue().CreateTimer();
        timer_.Interval(winrt::Windows::Foundation::TimeSpan{ kListIntervalTicks });
        timer_.Tick([this](auto const&, auto const&) {
            // The arrival line counts up with the clock, so it is refreshed on every tick, before the next answer.
            updateArrivalText();
            requestList();
        });
        timer_.Start();
        updateListing();
        updateDetails();
        requestList();
    }

    void AddSensorDialog::requestList()
    {
        if (!host_) {
            return;
        }
        std::shared_ptr<std::atomic<bool>> alive = alive_;
        host_->listSensorTopics([this, alive](const telaviva::MqttBrowseSnapshot& snapshot) {
            if (alive->load()) {
                onList(snapshot);
            }
        });
    }

    void AddSensorDialog::onList(const telaviva::MqttBrowseSnapshot& snapshot)
    {
        std::vector<Candidate> next;
        for (const telaviva::MqttBrowseTopic& topic : snapshot.topics) {
            for (const telaviva::MqttBrowseField& field : topic.fields) {
                next.push_back(Candidate{ topic.topic, field.field, field.text, field.kinds, field.pair, topic.availabilityTopic,
                                          topic.receivedAtMs });
            }
        }
        // An answer equal to the last one changes nothing, so it does no work at all.
        const bool same = snapshot.state == state_ && snapshot.error == error_ && snapshot.truncated == truncated_ &&
                          next.size() == candidates_.size() &&
                          std::equal(next.begin(), next.end(), candidates_.begin(),
                                     [](const Candidate& a, const Candidate& b) { return a.sameAs(b); });
        if (same) {
            return;
        }
        state_ = snapshot.state;
        error_ = snapshot.error;
        truncated_ = snapshot.truncated;
        candidates_ = std::move(next);
        syncRows();
        TruncatedText().Visibility(visibilityOf(truncated_));
        updateListing();
        updateDetails();
    }

    void AddSensorDialog::updateListing()
    {
        if (error_ && *error_ == "subscribe_denied") {
            // The server refuses the wildcard subscription that lists topics. The user can still type a topic.
            showListing(ListingBar(), xc::InfoBarSeverity::Warning, "sensors.add.refused");
            return;
        }
        if (error_) {
            const std::string_view key = telaviva::host::connectionErrorKey(*error_);
            if (!key.empty()) {
                showListing(ListingBar(), xc::InfoBarSeverity::Error, key);
                return;
            }
        }
        if (state_ == telaviva::MqttConnection::Disconnected) {
            showListing(ListingBar(), xc::InfoBarSeverity::Warning, "sensors.state.disconnected");
            return;
        }
        if (state_ != telaviva::MqttConnection::Connected || candidates_.empty()) {
            showListing(ListingBar(), xc::InfoBarSeverity::Informational, "sensors.add.listing");
            return;
        }
        ListingBar().IsOpen(false);
    }

    void AddSensorDialog::syncRows()
    {
        const std::vector<std::size_t> wanted = visibleCandidates();
        // Every row must still be a visible candidate, in the same order. A removed or moved row is not an append, so it rebuilds.
        bool keepsRows = true;
        std::size_t next = 0;
        for (const Row& row : rows_) {
            while (next < wanted.size() && !sameRow(row, candidates_[wanted[next]])) {
                ++next;
            }
            if (next == wanted.size()) {
                keepsRows = false;
                break;
            }
            ++next;
        }
        if (!keepsRows) {
            rebuildList();
            return;
        }

        // Only new topics (or changed values) arrived. The list itself is kept, so its selection and scroll position stay.
        // The new order is walked once: a row that stays is reused where it already is, and a new candidate is inserted at
        // its position. After each step the list holds the rows walked so far, then the rows not yet reached.
        std::vector<Row> previous = std::move(rows_);
        rows_.clear();
        rows_.reserve(wanted.size());
        std::size_t reused = 0;
        suppress_ = true;
        for (std::size_t position = 0; position < wanted.size(); ++position) {
            const Candidate& candidate = candidates_[wanted[position]];
            if (reused < previous.size() && sameRow(previous[reused], candidate)) {
                Row row = std::move(previous[reused]);
                ++reused;
                setRowText(row, candidate.text);
                rows_.push_back(std::move(row));
                continue;
            }
            Row row = makeRow(candidate);
            TopicList().Items().InsertAt(static_cast<std::uint32_t>(position), row.item);
            rows_.push_back(std::move(row));
        }
        selectChosen();
        suppress_ = false;
    }

    void AddSensorDialog::rebuildList()
    {
        suppress_ = true;
        TopicList().Items().Clear();
        rows_.clear();
        for (const std::size_t index : visibleCandidates()) {
            rows_.push_back(makeRow(candidates_[index]));
            TopicList().Items().Append(rows_.back().item);
        }
        selectChosen();
        suppress_ = false;
    }

    std::vector<std::size_t> AddSensorDialog::visibleCandidates()
    {
        const std::string needle = lowered(textOf(SearchBox()));
        std::vector<std::size_t> visible;
        for (std::size_t i = 0; i < candidates_.size(); ++i) {
            const Candidate& candidate = candidates_[i];
            if (needle.empty() || containsText(lowered(candidate.topic), needle) || containsText(lowered(candidate.field), needle)) {
                visible.push_back(i);
            }
        }
        return visible;
    }

    AddSensorDialog::Row AddSensorDialog::makeRow(const Candidate& candidate)
    {
        Row row;
        row.topic = candidate.topic;
        row.field = candidate.field;
        row.text = candidate.text;

        xc::StackPanel panel;
        panel.Spacing(2);
        xc::TextBlock topicText;
        topicText.Text(utf8(candidate.topic));
        topicText.TextWrapping(xaml::TextWrapping::Wrap);
        panel.Children().Append(topicText);
        if (!candidate.field.empty()) {
            xc::TextBlock fieldText;
            fieldText.Text(utf8(candidate.field));
            fieldText.TextWrapping(xaml::TextWrapping::Wrap);
            panel.Children().Append(fieldText);
        }
        xc::TextBlock valueText;
        valueText.Text(utf8(candidate.text));
        valueText.TextWrapping(xaml::TextWrapping::Wrap);
        valueText.Style(captionStyle());
        panel.Children().Append(valueText);

        row.item = panel;
        row.valueText = valueText;
        return row;
    }

    void AddSensorDialog::setRowText(Row& row, const std::string& text)
    {
        // Only a changed text is written, so a row whose value did not move costs nothing.
        if (row.text == text) {
            return;
        }
        row.text = text;
        row.valueText.Text(utf8(text));
    }

    bool AddSensorDialog::sameRow(const Row& row, const Candidate& candidate)
    {
        return row.topic == candidate.topic && row.field == candidate.field;
    }

    void AddSensorDialog::selectChosen()
    {
        // The chosen source stays selected across a change of rows.
        int selected = -1;
        if (hasChoice_) {
            for (std::size_t r = 0; r < rows_.size(); ++r) {
                if (rows_[r].topic == chosenTopic_ && rows_[r].field == chosenField_) {
                    selected = static_cast<int>(r);
                    break;
                }
            }
        }
        TopicList().SelectedIndex(selected);
    }

    void AddSensorDialog::onPick(std::size_t row)
    {
        if (row >= rows_.size()) {
            return;
        }
        const std::string topic = rows_[row].topic;
        const std::string field = rows_[row].field;
        // A row that is already the choice, selected again by a rebuild, must not overwrite what the user typed.
        if (hasChoice_ && topic == chosenTopic_ && field == chosenField_) {
            return;
        }
        // The manual boxes mirror the pick, so the topic and field read the same whichever way it was made.
        suppress_ = true;
        TopicBox().Text(utf8(topic));
        FieldBox().Text(utf8(field));
        suppress_ = false;
        chooseSource(topic, field, true);
    }

    void AddSensorDialog::onManualChanged()
    {
        if (suppress_) {
            return;
        }
        const std::string topic = textOf(TopicBox());
        const std::string field = textOf(FieldBox());
        if (!telaviva::isValidSensorTopic(topic) || !telaviva::isValidSensorField(field)) {
            hasChoice_ = false;
            updateDetails();
            return;
        }
        chooseSource(topic, field, false);
    }

    void AddSensorDialog::chooseSource(const std::string& topic, const std::string& field, bool fromList)
    {
        hasChoice_ = true;
        chosenTopic_ = topic;
        chosenField_ = field;
        const Candidate* candidate = findCandidate(topic, field);
        // A field the browse list knows allows only the kinds its messages fit. A typed one allows both.
        const bool numericOk = !candidate || hasKind(candidate->kinds, telaviva::SensorKind::Numeric);
        const bool booleanOk = !candidate || hasKind(candidate->kinds, telaviva::SensorKind::Boolean);

        suppress_ = true;
        setTypeEnabled(TypeBox(), kTypeNumber, numericOk);
        setTypeEnabled(TypeBox(), kTypeBoolean, booleanOk);
        const int index = TypeBox().SelectedIndex();
        const bool current = (index == kTypeNumber && numericOk) || (index == kTypeBoolean && booleanOk);
        if (fromList || !current) {
            TypeBox().SelectedIndex(numericOk ? kTypeNumber : (booleanOk ? kTypeBoolean : -1));
        }

        Suggestion next;
        next.name = telaviva::host::defaultSensorName(topic, field);
        if (candidate && candidate->pair) {
            next.present = candidate->pair->first;
            next.absent = candidate->pair->second;
        } else {
            next.present = "true";
            next.absent = "false";
        }
        if (candidate) {
            next.availability = candidate->availabilityTopic;
        }
        const Suggestion previous = suggested_;
        applySuggestion(NameBox(), previous.name, next.name, fromList);
        applySuggestion(PresentBox(), previous.present, next.present, fromList);
        applySuggestion(AbsentBox(), previous.absent, next.absent, fromList);
        applySuggestion(AvailabilityBox(), previous.availability, next.availability, fromList);
        suggested_ = next;
        suppress_ = false;
        updateDetails();
    }

    void AddSensorDialog::onKindChanged()
    {
        // A boolean sensor needs its two texts; they are filled only where the user has not typed one.
        if (isBoolean()) {
            suppress_ = true;
            applySuggestion(PresentBox(), std::string{}, suggested_.present, false);
            applySuggestion(AbsentBox(), std::string{}, suggested_.absent, false);
            suppress_ = false;
        }
        updateDetails();
    }

    const AddSensorDialog::Candidate* AddSensorDialog::findCandidate(const std::string& topic, const std::string& field) const
    {
        for (const Candidate& candidate : candidates_) {
            if (candidate.topic == topic && candidate.field == field) {
                return &candidate;
            }
        }
        return nullptr;
    }

    void AddSensorDialog::updateDetails()
    {
        const bool boolean = isBoolean();
        DetailsPanel().Visibility(visibilityOf(hasChoice_));
        PresentBox().Visibility(visibilityOf(boolean));
        AbsentBox().Visibility(visibilityOf(boolean));

        // The current value is the last message the browse session saw for the field. It is not shown when there is none.
        const Candidate* candidate = hasChoice_ ? findCandidate(chosenTopic_, chosenField_) : nullptr;
        if (candidate && !candidate->text.empty()) {
            CurrentText().Text(winrt::hstring{ telaviva::host::fillPlaceholder(telaviva::host::Str("sensors.add.current"), L"{0}", wide(utf8(candidate->text))) });
            CurrentText().Visibility(xaml::Visibility::Visible);
        } else {
            CurrentText().Visibility(xaml::Visibility::Collapsed);
        }
        // The arrival line uses the topic's time from the list, worded as the Sensors page words a saved sensor's last message.
        ArrivalText().Visibility(visibilityOf(candidate && candidate->receivedAtMs));
        updateArrivalText();
        updateAddEnabled();
    }

    void AddSensorDialog::updateArrivalText()
    {
        const Candidate* candidate = hasChoice_ && host_ ? findCandidate(chosenTopic_, chosenField_) : nullptr;
        if (!candidate || !candidate->receivedAtMs) {
            return;
        }
        const winrt::hstring text{ telaviva::host::receivedAgoText(*candidate->receivedAtMs, host_->sensorNowMs()) };
        if (ArrivalText().Text() != text) {
            ArrivalText().Text(text);
        }
    }

    bool AddSensorDialog::isBoolean()
    {
        return TypeBox().SelectedIndex() == kTypeBoolean;
    }

    bool AddSensorDialog::isValid()
    {
        if (!host_ || !hasChoice_) {
            return false;
        }
        const int index = TypeBox().SelectedIndex();
        if (index != kTypeNumber && index != kTypeBoolean) {
            return false;
        }
        if (!telaviva::isValidSensorTopic(chosenTopic_) || !telaviva::isValidSensorField(chosenField_)) {
            return false;
        }
        const Candidate* candidate = findCandidate(chosenTopic_, chosenField_);
        const telaviva::SensorKind kind = index == kTypeBoolean ? telaviva::SensorKind::Boolean : telaviva::SensorKind::Numeric;
        if (candidate && !hasKind(candidate->kinds, kind)) {
            return false;
        }
        const std::string availability = textOf(AvailabilityBox());
        if (!availability.empty() && !telaviva::isValidSensorTopic(availability)) {
            return false;
        }
        if (!telaviva::normalizeSensorName(textOf(NameBox()))) {
            return false;
        }
        if (kind == telaviva::SensorKind::Boolean && !telaviva::isValidBooleanPair(textOf(PresentBox()), textOf(AbsentBox()))) {
            return false;
        }
        return host_->latestSnapshot().settings.sensors.items.size() < kMaxSensors;
    }

    void AddSensorDialog::updateAddEnabled()
    {
        IsPrimaryButtonEnabled(isValid());
    }

    void AddSensorDialog::onAdd(xc::ContentDialogButtonClickEventArgs const& args)
    {
        if (!isValid()) {
            args.Cancel(true);
            return;
        }
        const bool boolean = isBoolean();
        telaviva::SensorItem item;
        // isValid has checked the name, so it normalizes here.
        item.name = *telaviva::normalizeSensorName(textOf(NameBox()));
        item.kind = boolean ? telaviva::SensorKind::Boolean : telaviva::SensorKind::Numeric;
        item.topic = chosenTopic_;
        item.field = chosenField_;
        item.availabilityTopic = textOf(AvailabilityBox());
        if (boolean) {
            item.present = textOf(PresentBox());
            item.absent = textOf(AbsentBox());
        }

        telaviva::SensorSettings sensors = host_->latestSnapshot().settings.sensors;
        // addSensor refuses only what isValid already refused (a full list or an invalid name), so the cancel is a safety net.
        if (!telaviva::addSensor(sensors, std::move(item))) {
            args.Cancel(true);
            return;
        }
        host_->submit(telaviva::buildSensorsPayload(sensors));
    }
}
