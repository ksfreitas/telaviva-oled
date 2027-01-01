#include "SensorListFilter.h"

#include <windows.h>

#include <limits>

namespace telaviva {

namespace {

// UTF-8 to UTF-16. Invalid bytes are replaced by the system, so only an empty input gives an empty result.
std::wstring toWide(std::string_view text)
{
    if (text.empty() || text.size() > static_cast<std::size_t>(std::numeric_limits<int>::max())) {
        return std::wstring();
    }
    const int length = static_cast<int>(text.size());
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), length, nullptr, 0);
    if (size <= 0) {
        return std::wstring();
    }
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    if (MultiByteToWideChar(CP_UTF8, 0, text.data(), length, wide.data(), size) <= 0) {
        return std::wstring();
    }
    return wide;
}

// Simple Unicode lowercase in the invariant locale, so an accented capital and its small letter fold to the same key. Text
// that cannot be mapped keeps its case.
std::wstring lowercase(const std::wstring& text)
{
    if (text.empty()) {
        return text;
    }
    const int length = static_cast<int>(text.size());
    const int size = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, text.c_str(), length, nullptr, 0, nullptr, nullptr, 0);
    if (size <= 0) {
        return text;
    }
    std::wstring lower(static_cast<std::size_t>(size), L'\0');
    if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_LOWERCASE, text.c_str(), length, lower.data(), size, nullptr, nullptr, 0) <= 0) {
        return text;
    }
    return lower;
}

}  // namespace

bool browseAnswerIsFinal(HaConnection state)
{
    return state == HaConnection::Connected || state == HaConnection::Disconnected;
}

SensorSearchEntry makeSensorSearchEntry(std::string_view name, std::string_view entityId, std::string_view text, bool relevant)
{
    SensorSearchEntry entry;
    entry.name = lowercase(toWide(name));
    entry.entityId = lowercase(toWide(entityId));
    entry.text = lowercase(toWide(text));
    entry.relevant = relevant;
    return entry;
}

std::wstring sensorSearchKey(std::string_view query)
{
    return lowercase(toWide(query));
}

std::vector<std::size_t> visibleSensorEntries(const std::vector<SensorSearchEntry>& entries, const std::wstring& key, bool showAll)
{
    std::vector<std::size_t> visible;
    for (std::size_t i = 0; i < entries.size(); ++i) {
        const SensorSearchEntry& entry = entries[i];
        if (!showAll && !entry.relevant) {
            continue;
        }
        if (key.empty() || entry.name.find(key) != std::wstring::npos || entry.entityId.find(key) != std::wstring::npos ||
            entry.text.find(key) != std::wstring::npos) {
            visible.push_back(i);
        }
    }
    return visible;
}

std::string suggestedSensorName(std::string_view name, std::string_view entityId)
{
    if (!name.empty()) {
        return std::string(name);
    }
    const std::size_t dot = entityId.find('.');
    if (dot == std::string_view::npos || entityId.find('.', dot + 1) != std::string_view::npos) {
        return std::string();
    }
    return std::string(entityId.substr(dot + 1));
}

}  // namespace telaviva
