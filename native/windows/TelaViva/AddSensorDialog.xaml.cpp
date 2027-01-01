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

xaml::Visibility visibilityOf(bool shown)
{
    return shown ? xaml::Visibility::Visible : xaml::Visibility::Collapsed;
}

xaml::Style captionStyle()
{
    return xaml::Application::Current().Resources().Lookup(winrt::box_value(winrt::hstring{ L"CaptionTextBlockStyle" })).as<xaml::Style>();
}

// Sets a text box from a suggestion. A text the user changed is kept: the box takes the new suggestion only when it is empty
// or still holds the previous suggestion.
void applySuggestion(const xc::TextBox& box, const std::string& previous, const std::string& next)
{
    const std::string current = textOf(box);
    if (current.empty() || current == previous) {
        box.Text(utf8(next));
    }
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

    std::string AddSensorDialog::Candidate::displayName() const
    {
        return name.empty() ? entityId : name;
    }

    std::string AddSensorDialog::Candidate::valueLine() const
    {
        if (text.empty()) {
            return {};
        }
        if (unit && !unit->empty()) {
            return text + " " + *unit;
        }
        return text;
    }

    bool AddSensorDialog::Candidate::sameAs(const Candidate& other) const
    {
        return entityId == other.entityId && name == other.name && kind == other.kind && unit == other.unit &&
               text == other.text && relevant == other.relevant;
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
        winrt::Microsoft::UI::Xaml::Automation::AutomationProperties::SetName(EntityList(), loc("sensors.add.entities"));
        ShowAllBox().Content(winrt::box_value(loc("sensors.add.showAll")));
        TruncatedText().Text(loc("sensors.add.truncated"));
        ManualButton().Content(winrt::box_value(loc("sensors.add.typeEntity")));
        EntityBox().Header(winrt::box_value(loc("sensors.add.entityId.label")));
        EntityErrorText().Text(loc("sensors.add.entityId.invalid"));
        NameBox().Header(winrt::box_value(loc("sensors.add.name")));

        ManualButton().Click([this](auto const&, auto const&) {
            ManualPanel().Visibility(xaml::Visibility::Visible);
            ManualButton().Visibility(xaml::Visibility::Collapsed);
            EntityBox().Focus(xaml::FocusState::Programmatic);
        });
        SearchBox().TextChanged([this](auto const&, auto const&) {
            if (!suppress_) {
                rebuildList();
            }
        });
        ShowAllBox().Checked([this](auto const&, auto const&) {
            showAll_ = true;
            rebuildList();
        });
        ShowAllBox().Unchecked([this](auto const&, auto const&) {
            showAll_ = false;
            rebuildList();
        });
        EntityList().SelectionChanged([this](auto const&, auto const&) {
            if (suppress_) {
                return;
            }
            const int row = EntityList().SelectedIndex();
            if (row >= 0 && static_cast<std::size_t>(row) < rows_.size()) {
                onPick(static_cast<std::size_t>(row));
            }
        });
        EntityBox().TextChanged([this](auto const&, auto const&) { onManualChanged(); });
        NameBox().TextChanged([this](auto const&, auto const&) {
            if (!suppress_) {
                updateAddEnabled();
            }
        });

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

        // The address comes from the saved server; the stored token is used, since the dialog has no token field of its own.
        host_->startSensorBrowse(host_->latestSnapshot().settings.sensors.server.url, std::string{});
        timer_ = DispatcherQueue().CreateTimer();
        timer_.Interval(winrt::Windows::Foundation::TimeSpan{ kListIntervalTicks });
        timer_.Tick([this](auto const&, auto const&) { requestList(); });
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
        host_->listSensorEntities([this, alive](const telaviva::HaBrowseSnapshot& snapshot) {
            if (alive->load()) {
                onList(snapshot);
            }
        });
    }

    void AddSensorDialog::onList(const telaviva::HaBrowseSnapshot& snapshot)
    {
        std::vector<Candidate> next;
        next.reserve(snapshot.entities.size());
        for (const telaviva::HaBrowseEntity& entity : snapshot.entities) {
            next.push_back(Candidate{ entity.entityId, entity.name, entity.kind, entity.unit, entity.text, entity.relevant });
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
        if (error_) {
            const std::string_view key = telaviva::host::connectionErrorKey(*error_);
            if (!key.empty()) {
                showListing(ListingBar(), xc::InfoBarSeverity::Error, key);
                return;
            }
        }
        if (state_ == telaviva::HaConnection::Disconnected) {
            showListing(ListingBar(), xc::InfoBarSeverity::Warning, "sensors.state.disconnected");
            return;
        }
        if (state_ != telaviva::HaConnection::Connected) {
            showListing(ListingBar(), xc::InfoBarSeverity::Informational, "sensors.add.listing");
            return;
        }
        // Connected, but no row is shown: the server has no entity, or the search and Show all filters hide them all.
        if (rows_.empty()) {
            showListing(ListingBar(), xc::InfoBarSeverity::Informational, "sensors.add.empty");
            return;
        }
        ListingBar().IsOpen(false);
    }

    void AddSensorDialog::syncRows()
    {
        const std::vector<std::size_t> visible = visibleCandidates();
        // The rows are kept when the same entities are visible in the same order; their texts follow the answer.
        bool sameRows = visible.size() == rows_.size();
        for (std::size_t i = 0; sameRows && i < visible.size(); ++i) {
            sameRows = rows_[i].entityId == candidates_[visible[i]].entityId;
        }
        if (!sameRows) {
            rebuildList();
            return;
        }
        for (std::size_t i = 0; i < visible.size(); ++i) {
            setRowText(rows_[i], candidates_[visible[i]]);
        }
    }

    void AddSensorDialog::rebuildList()
    {
        suppress_ = true;
        EntityList().Items().Clear();
        rows_.clear();
        for (const std::size_t index : visibleCandidates()) {
            rows_.push_back(makeRow(candidates_[index]));
            EntityList().Items().Append(rows_.back().item);
        }
        selectChosen();
        suppress_ = false;
        updateListing();
    }

    std::vector<std::size_t> AddSensorDialog::visibleCandidates()
    {
        const std::string needle = lowered(textOf(SearchBox()));
        std::vector<std::size_t> visible;
        for (std::size_t i = 0; i < candidates_.size(); ++i) {
            const Candidate& candidate = candidates_[i];
            if (!showAll_ && !candidate.relevant) {
                continue;
            }
            // The search matches the name, the entity ID and the value, ignoring case.
            if (needle.empty() || containsText(lowered(candidate.name), needle) ||
                containsText(lowered(candidate.entityId), needle) || containsText(lowered(candidate.valueLine()), needle)) {
                visible.push_back(i);
            }
        }
        return visible;
    }

    AddSensorDialog::Row AddSensorDialog::makeRow(const Candidate& candidate)
    {
        Row row;
        row.entityId = candidate.entityId;
        row.name = candidate.displayName();
        row.value = candidate.valueLine();

        // The name is the main text, with the entity ID under it; the value and its unit sit on the right.
        xc::StackPanel labels;
        labels.Spacing(2);
        xc::TextBlock nameText;
        nameText.Text(utf8(row.name));
        nameText.TextWrapping(xaml::TextWrapping::Wrap);
        labels.Children().Append(nameText);
        xc::TextBlock idText;
        idText.Text(utf8(candidate.entityId));
        idText.TextWrapping(xaml::TextWrapping::Wrap);
        idText.Style(captionStyle());
        labels.Children().Append(idText);

        xc::TextBlock valueText;
        valueText.Text(utf8(row.value));
        valueText.VerticalAlignment(xaml::VerticalAlignment::Center);
        valueText.Margin(xaml::Thickness{ 12.0, 0.0, 0.0, 0.0 });

        xc::ColumnDefinition labelColumn;
        labelColumn.Width(xaml::GridLength{ 1.0, xaml::GridUnitType::Star });
        xc::ColumnDefinition valueColumn;
        valueColumn.Width(xaml::GridLength{ 0.0, xaml::GridUnitType::Auto });
        xc::Grid item;
        item.ColumnDefinitions().Append(labelColumn);
        item.ColumnDefinitions().Append(valueColumn);
        xc::Grid::SetColumn(labels, 0);
        xc::Grid::SetColumn(valueText, 1);
        item.Children().Append(labels);
        item.Children().Append(valueText);

        row.item = item;
        row.nameText = nameText;
        row.valueText = valueText;
        return row;
    }

    void AddSensorDialog::setRowText(Row& row, const Candidate& candidate)
    {
        // Only a changed text is written, so a row whose entity did not change costs nothing.
        const std::string name = candidate.displayName();
        if (row.name != name) {
            row.name = name;
            row.nameText.Text(utf8(name));
        }
        const std::string value = candidate.valueLine();
        if (row.value != value) {
            row.value = value;
            row.valueText.Text(utf8(value));
        }
    }

    void AddSensorDialog::selectChosen()
    {
        // The chosen entity stays selected across a change of rows.
        int selected = -1;
        if (hasChoice_) {
            for (std::size_t r = 0; r < rows_.size(); ++r) {
                if (rows_[r].entityId == chosenEntity_) {
                    selected = static_cast<int>(r);
                    break;
                }
            }
        }
        EntityList().SelectedIndex(selected);
    }

    void AddSensorDialog::onPick(std::size_t row)
    {
        if (row >= rows_.size()) {
            return;
        }
        const std::string entityId = rows_[row].entityId;
        // A row that is already the choice, selected again by a rebuild, must not overwrite what the user typed.
        if (hasChoice_ && entityId == chosenEntity_) {
            return;
        }
        // The entity ID box mirrors the pick, so the choice reads the same whichever way it was made.
        suppress_ = true;
        EntityBox().Text(utf8(entityId));
        suppress_ = false;
        chooseEntity(entityId);
    }

    void AddSensorDialog::onManualChanged()
    {
        if (suppress_) {
            return;
        }
        const std::string entityId = textOf(EntityBox());
        const Candidate* candidate = findCandidate(entityId);
        // The dialog accepts an ID the list holds, or one whose domain gives a sensor kind.
        const bool accepted = candidate || telaviva::sensorKindForEntity(entityId).has_value();
        if (entityId.empty() || !accepted) {
            hasChoice_ = false;
            EntityErrorText().Visibility(visibilityOf(!entityId.empty()));
            suppress_ = true;
            selectChosen();
            suppress_ = false;
            updateDetails();
            return;
        }
        chooseEntity(entityId);
    }

    void AddSensorDialog::chooseEntity(const std::string& entityId)
    {
        const Candidate* candidate = findCandidate(entityId);
        const std::optional<telaviva::SensorKind> kind =
            candidate ? std::optional<telaviva::SensorKind>{ candidate->kind } : telaviva::sensorKindForEntity(entityId);
        if (!kind) {
            return;
        }
        hasChoice_ = true;
        chosenEntity_ = entityId;
        chosenKind_ = *kind;
        EntityErrorText().Visibility(xaml::Visibility::Collapsed);

        // The name follows the entity's friendly name, unless the user has typed a name of their own.
        const std::string name = candidate ? candidate->displayName() : entityId;
        suppress_ = true;
        applySuggestion(NameBox(), suggestedName_, name);
        suggestedName_ = name;
        selectChosen();
        suppress_ = false;
        updateDetails();
    }

    const AddSensorDialog::Candidate* AddSensorDialog::findCandidate(const std::string& entityId) const
    {
        for (const Candidate& candidate : candidates_) {
            if (candidate.entityId == entityId) {
                return &candidate;
            }
        }
        return nullptr;
    }

    void AddSensorDialog::updateDetails()
    {
        DetailsPanel().Visibility(visibilityOf(hasChoice_));

        // The current value is the last state the browse session saw for the entity. It is not shown when there is none.
        const Candidate* candidate = hasChoice_ ? findCandidate(chosenEntity_) : nullptr;
        if (candidate && !candidate->text.empty()) {
            const std::wstring text = telaviva::host::fillPlaceholder(telaviva::host::Str("sensors.add.current"), L"{0}",
                                                                      wide(utf8(candidate->valueLine())));
            CurrentText().Text(winrt::hstring{ text });
            CurrentText().Visibility(xaml::Visibility::Visible);
        } else {
            CurrentText().Visibility(xaml::Visibility::Collapsed);
        }
        updateAddEnabled();
    }

    bool AddSensorDialog::isValid()
    {
        if (!host_ || !hasChoice_) {
            return false;
        }
        if (!telaviva::isValidEntityId(chosenEntity_)) {
            return false;
        }
        if (!telaviva::normalizeSensorName(textOf(NameBox()))) {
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
        telaviva::SensorItem item;
        // isValid has checked the name, so it normalizes here.
        item.name = *telaviva::normalizeSensorName(textOf(NameBox()));
        item.kind = chosenKind_;
        item.entityId = chosenEntity_;

        telaviva::SensorSettings sensors = host_->latestSnapshot().settings.sensors;
        // addSensor refuses only what isValid already refused (a full list or an invalid name), so the cancel is a safety net.
        if (!telaviva::addSensor(sensors, std::move(item))) {
            args.Cancel(true);
            return;
        }
        host_->submit(telaviva::buildSensorsPayload(sensors));
    }
}
