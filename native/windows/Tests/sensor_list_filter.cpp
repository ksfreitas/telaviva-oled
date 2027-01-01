// Tests for the Add sensor list rules: the search ignores case for any Unicode letter, it reads the name, the entity ID and the
// state text, Show all decides which entities are listed, and the suggested name of a chosen entity. The functions are pure,
// so each test states its entries and compares the visible positions.
// Non-ASCII text is written as UTF-8 byte escapes, so the result does not depend on the compiler's source encoding.
#include "TestHarness.h"

#include "Platform/SensorListFilter.h"

#include <cstddef>
#include <string>
#include <vector>

namespace {

using telaviva::makeSensorSearchEntry;
using telaviva::SensorSearchEntry;
using telaviva::sensorSearchKey;
using telaviva::suggestedSensorName;
using telaviva::visibleSensorEntries;

using Positions = std::vector<std::size_t>;

// Index 0: a relevant sensor with a non-ASCII name. Index 1: a relevant sensor whose state text is 310. Index 2: a boolean
// sensor that Show all adds. Index 3: a relevant sensor with no name.
std::vector<SensorSearchEntry> sampleEntries()
{
    return {
        makeSensorSearchEntry("\xC3\x81" "rea", "sensor.area_m2", "42", true),
        makeSensorSearchEntry("Office lux", "sensor.office_lux", "310", true),
        makeSensorSearchEntry("Door", "binary_sensor.door", "on", false),
        makeSensorSearchEntry("", "sensor.unnamed", "", true),
    };
}

}  // namespace

TEST(sensor_list_search_matches_a_non_ascii_name_ignoring_case)
{
    const std::vector<SensorSearchEntry> entries = sampleEntries();
    // "Área" with a capital A-acute, searched with the small letter, and with the capital in upper case.
    CHECK(visibleSensorEntries(entries, sensorSearchKey("\xC3\xA1" "rea"), false) == Positions{ 0 });
    CHECK(visibleSensorEntries(entries, sensorSearchKey("\xC3\x81" "REA"), false) == Positions{ 0 });
}

TEST(sensor_list_search_folds_cyrillic_case)
{
    // "Привет" (capital P) is found with "привет" (small p), and the other way round.
    const std::vector<SensorSearchEntry> entries = {
        makeSensorSearchEntry("\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82", "sensor.hello", "", true),
    };
    CHECK(visibleSensorEntries(entries, sensorSearchKey("\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82"), false) == Positions{ 0 });
    const std::vector<SensorSearchEntry> lower = {
        makeSensorSearchEntry("\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82", "sensor.hello", "", true),
    };
    CHECK(visibleSensorEntries(lower, sensorSearchKey("\xD0\x9F\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82"), false) == Positions{ 0 });
}

TEST(sensor_list_search_reads_the_name_the_entity_id_and_the_state_text)
{
    const std::vector<SensorSearchEntry> entries = sampleEntries();
    // The name: "lux" is in "Office lux" and in the entity ID of the same entry, which is listed once.
    CHECK(visibleSensorEntries(entries, sensorSearchKey("LUX"), false) == Positions{ 1 });
    // The entity ID of the entry with no name.
    CHECK(visibleSensorEntries(entries, sensorSearchKey("unnamed"), false) == Positions{ 3 });
    // The state text: "310" is the state of entry 1.
    CHECK(visibleSensorEntries(entries, sensorSearchKey("31"), false) == Positions{ 1 });
    // Nothing matches a text that none of the three fields holds.
    CHECK(visibleSensorEntries(entries, sensorSearchKey("zzz"), false).empty());
}

TEST(sensor_list_empty_search_lists_every_relevant_entity)
{
    const std::vector<SensorSearchEntry> entries = sampleEntries();
    CHECK(visibleSensorEntries(entries, sensorSearchKey(""), false) == (Positions{ 0, 1, 3 }));
}

TEST(sensor_list_show_all_adds_the_entities_that_are_not_relevant)
{
    const std::vector<SensorSearchEntry> entries = sampleEntries();
    CHECK(visibleSensorEntries(entries, sensorSearchKey("door"), false).empty());
    CHECK(visibleSensorEntries(entries, sensorSearchKey("door"), true) == Positions{ 2 });
    CHECK(visibleSensorEntries(entries, sensorSearchKey(""), true) == (Positions{ 0, 1, 2, 3 }));
}

TEST(sensor_list_browse_answer_is_final_once_connected_or_failed)
{
    // A connecting or disabled browse is still on its way, so the dialog keeps reading the list.
    CHECK(!telaviva::browseAnswerIsFinal(telaviva::HaConnection::Disabled));
    CHECK(!telaviva::browseAnswerIsFinal(telaviva::HaConnection::Connecting));
    // A connected list does not change, and a failed session never will, so both are final.
    CHECK(telaviva::browseAnswerIsFinal(telaviva::HaConnection::Connected));
    CHECK(telaviva::browseAnswerIsFinal(telaviva::HaConnection::Disconnected));
}

TEST(sensor_list_suggested_name_is_the_friendly_name_or_the_part_after_the_dot)
{
    CHECK(suggestedSensorName("Office illuminance", "sensor.office_illuminance") == std::string("Office illuminance"));
    CHECK(suggestedSensorName("", "sensor.office_illuminance") == std::string("office_illuminance"));
    // An ID without exactly one dot has no object part to suggest.
    CHECK(suggestedSensorName("", "sensor").empty());
    CHECK(suggestedSensorName("", "a.b.c").empty());
    CHECK(suggestedSensorName("", "sensor.").empty());
}
