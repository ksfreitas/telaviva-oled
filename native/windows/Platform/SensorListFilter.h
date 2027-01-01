#pragma once
// The rules of the Add sensor list, as pure functions that the dialog and the tests share. The search matches the name, the
// entity ID and the state text of each entity, ignoring case for any letter (not only ASCII), as the macOS list does; the unit
// is not searched. Show all decides whether the entities that are not relevant are listed. The keys of an entity are made
// once per list, so a keystroke only lowercases the search text and compares it.
#include "SensorSettings.h"

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

namespace telaviva {

// Whether a browse answer is final: a connected list does not change, and a failed session never will, so the dialog
// stops reading it. A connecting or disabled answer is not final.
bool browseAnswerIsFinal(HaConnection state);

// One entity of the list, with the lowercase keys of the fields the search reads.
struct SensorSearchEntry {
    std::wstring name;
    std::wstring entityId;
    std::wstring text;
    bool relevant = false;
};

// The search entry of one entity. Call it when the list changes, not on each keystroke.
SensorSearchEntry makeSensorSearchEntry(std::string_view name, std::string_view entityId, std::string_view text, bool relevant);

// The search key of the text typed in the search box: lowercase in the invariant locale. Empty text gives an empty key.
std::wstring sensorSearchKey(std::string_view query);

// The positions of the entries the list shows, in list order: the relevant entries unless showAll is set, narrowed to those
// whose name, entity ID or state text contains the key. An empty key keeps every entry of the chosen set.
std::vector<std::size_t> visibleSensorEntries(const std::vector<SensorSearchEntry>& entries, const std::wstring& key, bool showAll);

// The name suggested for an entity chosen for a new sensor: the entity's name when it has one, otherwise the text after the
// dot of its ID (sensor.office_illuminance gives office_illuminance). An ID without exactly one dot gives an empty name.
std::string suggestedSensorName(std::string_view name, std::string_view entityId);

}  // namespace telaviva
