// Checks the Windows UI string tables. Both locales must define the same keys,
// no value may be blank or use "Mac" wording, and keys must be plain identifiers.
// Reads TelaViva/Strings/<locale>/Resources.resw; a missing file fails the tests that need it.
// The source scan finds every literal key passed to loc(), Str() or wstr() in TelaViva\**\*.cpp
// and checks it in both locales; it is skipped when TELAVIVA_TEST_FIXTURES is unset.
#include <windows.h>

#include "TestHarness.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace {

namespace fs = std::filesystem;

using Entries = std::map<std::string, std::string>;

// Same layout rule as the JSON fixtures: the env var points at Tests\fixtures,
// otherwise the exe lives in native\windows\build\x64\Release.
fs::path stringsDirectory()
{
    char* override = nullptr;
    size_t length = 0;
    if (_dupenv_s(&override, &length, "TELAVIVA_TEST_FIXTURES") == 0 && override != nullptr) {
        const fs::path fixtures(override);
        std::free(override);
        return fixtures / ".." / ".." / "TelaViva" / "Strings";
    }
    std::wstring buffer(32768, L'\0');
    buffer.resize(GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size())));
    return fs::path(buffer).parent_path() / ".." / ".." / ".." / "TelaViva" / "Strings";
}

fs::path reswPath(const char* locale)
{
    return stringsDirectory() / locale / "Resources.resw";
}

// Decodes the five predefined XML entities in one pass so "&amp;lt;" stays "&lt;".
std::string unescapeXml(const std::string& text)
{
    static const std::pair<std::string_view, char> entities[] = {
        {"&amp;", '&'}, {"&lt;", '<'}, {"&gt;", '>'}, {"&quot;", '"'}, {"&apos;", '\''}};
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        bool decoded = false;
        for (const auto& [entity, ch] : entities) {
            if (std::string_view(text).substr(i).starts_with(entity)) {
                out.push_back(ch);
                i += entity.size() - 1;
                decoded = true;
                break;
            }
        }
        if (!decoded) {
            out.push_back(text[i]);
        }
    }
    return out;
}

// Returns an empty map when the file is missing, so the tests fail instead of crashing.
Entries loadResw(const fs::path& file)
{
    Entries entries;
    if (!fs::is_regular_file(file)) {
        return entries;
    }
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    const std::string xml = text.str();

    // Values may span lines, so [\s\S] is used instead of '.'.
    static const std::regex entry(R"re(<data\s+name="([^"]*)"[^>]*>\s*<value>([\s\S]*?)</value>)re");
    for (std::sregex_iterator it(xml.begin(), xml.end(), entry), end; it != end; ++it) {
        entries.emplace((*it)[1].str(), unescapeXml((*it)[2].str()));
    }
    return entries;
}

Entries loadLocale(const char* locale)
{
    return loadResw(reswPath(locale));
}

// Lists keys present in wanted but absent from available, joined for one failure message.
std::string missingKeys(const Entries& wanted, const Entries& available)
{
    std::string out;
    for (const auto& entry : wanted) {
        if (available.find(entry.first) == available.end()) {
            if (!out.empty()) {
                out += ", ";
            }
            out += entry.first;
        }
    }
    return out;
}

bool isBlank(const std::string& text)
{
    return std::all_of(text.begin(), text.end(),
                       [](unsigned char c) { return std::isspace(c) != 0; });
}

// Keys the code builds at run time: a literal ending in '.' is appended to a value. Each prefix
// must have at least one key in both locales.
const std::vector<std::string> kDynamicPrefixes = {
    "keepAwake.status.",
    "cameraStatus.",
    "hardwareKeys.status.",
    "inference.kind.",
    "ambient.status.",
    "ambient.unavailable.",
    "infraredStatus.",
};

// Returns the value of TELAVIVA_TEST_FIXTURES, or an empty path when it is unset.
fs::path fixturesOverride()
{
    char* override = nullptr;
    size_t length = 0;
    if (_dupenv_s(&override, &length, "TELAVIVA_TEST_FIXTURES") != 0 || override == nullptr) {
        return {};
    }
    const fs::path dir(override);
    std::free(override);
    return dir;
}

// Records the literal keys passed to loc(), Str() or wstr() in one source file. A literal that
// ends with '.' is a dynamic prefix. A match on a line whose first characters are "//" is skipped.
void collectLookupKeys(const fs::path& file, std::set<std::string>& keys, std::set<std::string>& prefixes)
{
    std::ifstream in(file, std::ios::binary);
    std::ostringstream buffer;
    buffer << in.rdbuf();
    const std::string source = buffer.str();

    static const std::regex lookup(R"re(\b(?:loc|Str|wstr)\s*\(\s*"([^"\\]*)")re");
    for (std::sregex_iterator it(source.begin(), source.end(), lookup), end; it != end; ++it) {
        const std::size_t pos = static_cast<std::size_t>(it->position(0));
        std::size_t lineStart = source.rfind('\n', pos);
        lineStart = (lineStart == std::string::npos) ? 0 : lineStart + 1;
        std::size_t first = lineStart;
        while (first < pos && (source[first] == ' ' || source[first] == '\t')) {
            ++first;
        }
        if (source.compare(first, 2, "//") == 0) {
            continue;
        }
        const std::string key = (*it)[1].str();
        if (!key.empty() && key.back() == '.') {
            prefixes.insert(key);
        } else {
            keys.insert(key);
        }
    }
}

// Lists the name attributes that occur more than once in one resw file.
std::string duplicateNames(const fs::path& file)
{
    std::ifstream in(file, std::ios::binary);
    std::ostringstream text;
    text << in.rdbuf();
    const std::string xml = text.str();

    static const std::regex nameAttr(R"re(<data\s+name="([^"]*)")re");
    std::map<std::string, int> counts;
    for (std::sregex_iterator it(xml.begin(), xml.end(), nameAttr), end; it != end; ++it) {
        ++counts[(*it)[1].str()];
    }
    std::string out;
    for (const auto& [name, count] : counts) {
        if (count > 1) {
            if (!out.empty()) {
                out += ", ";
            }
            out += name;
        }
    }
    return out;
}

}  // namespace

TEST(strings_keys_no_duplicate_names_in_a_resw_file)
{
    for (const char* locale : {"en-US", "pt-BR"}) {
        const std::string duplicates = duplicateNames(reswPath(locale));
        if (!duplicates.empty()) {
            std::printf("duplicate names in %s: %s\n", locale, duplicates.c_str());
        }
        CHECK_EQ(duplicates, std::string());
    }
}

// Every literal key the Windows code looks up must have a non-blank value in both locales.
TEST(strings_keys_literals_exist_in_both_locales)
{
    const fs::path fixtures = fixturesOverride();
    if (fixtures.empty()) {
        std::printf("SKIPPED strings_keys_literals_exist_in_both_locales: TELAVIVA_TEST_FIXTURES is not set\n");
        return;
    }
    // The fixtures folder is native\windows\Tests\fixtures, so four folders up is the repo root.
    const fs::path sourceRoot = fixtures / ".." / ".." / ".." / ".." / "native" / "windows" / "TelaViva";
    if (!fs::is_directory(sourceRoot)) {
        std::printf("missing source folder: %s\n", sourceRoot.string().c_str());
        CHECK(false);
        return;
    }

    std::set<std::string> keys;
    std::set<std::string> prefixes;
    for (const auto& entry : fs::recursive_directory_iterator(sourceRoot)) {
        if (entry.is_regular_file() && entry.path().extension().string() == ".cpp") {
            collectLookupKeys(entry.path(), keys, prefixes);
        }
    }
    // A scan that finds nothing would make the checks below pass for the wrong reason.
    CHECK(!keys.empty());

    std::string offenders;
    for (const std::string& prefix : prefixes) {
        if (std::find(kDynamicPrefixes.begin(), kDynamicPrefixes.end(), prefix) == kDynamicPrefixes.end()) {
            if (!offenders.empty()) {
                offenders += ", ";
            }
            offenders += "unlisted dynamic prefix " + prefix;
        }
    }
    for (const char* locale : {"en-US", "pt-BR"}) {
        const Entries entries = loadLocale(locale);
        for (const std::string& key : keys) {
            const auto found = entries.find(key);
            if (found == entries.end() || isBlank(found->second)) {
                if (!offenders.empty()) {
                    offenders += ", ";
                }
                offenders += std::string(locale) + ":" + key;
            }
        }
        for (const std::string& prefix : kDynamicPrefixes) {
            const auto first = entries.lower_bound(prefix);
            const bool present = first != entries.end() && first->first.compare(0, prefix.size(), prefix) == 0;
            if (!present) {
                if (!offenders.empty()) {
                    offenders += ", ";
                }
                offenders += std::string(locale) + ":" + prefix + "*";
            }
        }
    }
    CHECK_EQ(offenders, std::string());
}

TEST(strings_keys_files_exist_and_have_entries)
{
    for (const char* locale : {"en-US", "pt-BR"}) {
        const fs::path file = reswPath(locale);
        const bool exists = fs::is_regular_file(file);
        if (!exists) {
            std::printf("missing: %s\n", file.string().c_str());
        }
        CHECK(exists);
        const Entries entries = loadLocale(locale);
        if (entries.empty()) {
            std::printf("no entries in: %s\n", file.string().c_str());
        }
        CHECK(!entries.empty());
    }
}

TEST(strings_keys_match_between_locales)
{
    const Entries en = loadLocale("en-US");
    const Entries pt = loadLocale("pt-BR");

    const std::string enMissing = missingKeys(pt, en);
    if (!enMissing.empty()) {
        std::printf("en-US is missing keys: %s\n", enMissing.c_str());
    }
    CHECK_EQ(enMissing, std::string());

    const std::string ptMissing = missingKeys(en, pt);
    if (!ptMissing.empty()) {
        std::printf("pt-BR is missing keys: %s\n", ptMissing.c_str());
    }
    CHECK_EQ(ptMissing, std::string());
}

TEST(strings_monitor_control_help_keys_exist_in_both_locales)
{
    static const char* const required[] = {
        "control.brightness.help",
        "control.volume.help",
        "control.protectionBrightness.help",
    };
    std::string offenders;
    for (const char* locale : {"en-US", "pt-BR"}) {
        const Entries entries = loadLocale(locale);
        for (const char* key : required) {
            const auto found = entries.find(key);
            if (found == entries.end() || isBlank(found->second)) {
                if (!offenders.empty()) {
                    offenders += ", ";
                }
                offenders += std::string(locale) + ":" + key;
            }
        }
    }
    CHECK_EQ(offenders, std::string());
}

TEST(strings_keep_awake_keys_exist_in_both_locales)
{
    static const char* const required[] = {
        "keepAwake.toggle",
        "keepAwake.help",
        "keepAwake.monitoring",
        "keepAwake.status.disabled",
        "keepAwake.status.awaiting",
        "keepAwake.status.active",
        "keepAwake.status.policy",
        "keepAwake.status.unavailable",
        "keepAwake.status.suspended",
    };
    std::string offenders;
    for (const char* locale : {"en-US", "pt-BR"}) {
        const Entries entries = loadLocale(locale);
        for (const char* key : required) {
            const auto found = entries.find(key);
            if (found == entries.end() || isBlank(found->second)) {
                if (!offenders.empty()) {
                    offenders += ", ";
                }
                offenders += std::string(locale) + ":" + key;
            }
        }
    }
    CHECK_EQ(offenders, std::string());
}

TEST(strings_infrared_keys_exist_in_both_locales)
{
    // Keys of the infrared presence switch, its status line and the camera line suffix. Each must have a non-blank
    // value in both locales.
    static const char* const required[] = {
        "infrared.toggle",
        "infrared.help",
        "infraredStatus.ready",
        "infraredStatus.active",
        "infraredStatus.unusable",
        "infraredStatus.permission",
        "infraredStatus.busy",
        "infraredStatus.unsupported",
        "infraredStatus.error",
        "cameraSensor.infrared",
    };
    std::string offenders;
    for (const char* locale : {"en-US", "pt-BR"}) {
        const Entries entries = loadLocale(locale);
        for (const char* key : required) {
            const auto found = entries.find(key);
            if (found == entries.end() || isBlank(found->second)) {
                if (!offenders.empty()) {
                    offenders += ", ";
                }
                offenders += std::string(locale) + ":" + key;
            }
        }
    }
    CHECK_EQ(offenders, std::string());
}

TEST(strings_osd_keys_exist_in_both_locales)
{
    // Keys of the Keyboard page on-screen indicator section. Windows has the volume row only.
    static const char* const required[] = {
        "osd.title",
        "osd.volume.toggle",
        "osd.volume.help",
        "osd.footer",
        "osd.label.volume",
        "osd.caption",
        "osd.announce.volume",
        "osd.announce.muted",
    };
    std::string offenders;
    for (const char* locale : {"en-US", "pt-BR"}) {
        const Entries entries = loadLocale(locale);
        for (const char* key : required) {
            const auto found = entries.find(key);
            if (found == entries.end() || isBlank(found->second)) {
                if (!offenders.empty()) {
                    offenders += ", ";
                }
                offenders += std::string(locale) + ":" + key;
            }
        }
    }
    CHECK_EQ(offenders, std::string());
}

TEST(strings_values_not_blank)
{
    std::string offenders;
    for (const char* locale : {"en-US", "pt-BR"}) {
        for (const auto& entry : loadLocale(locale)) {
            if (isBlank(entry.second)) {
                if (!offenders.empty()) {
                    offenders += ", ";
                }
                offenders += std::string(locale) + ":" + entry.first;
            }
        }
    }
    CHECK_EQ(offenders, std::string());
}

TEST(strings_values_avoid_mac_wording)
{
    // "Mac" must be a whole word, so text such as "Machine" stays allowed.
    static const std::regex wholeMac(R"(\bMac\b)");
    std::string offenders;
    for (const char* locale : {"en-US", "pt-BR"}) {
        for (const auto& entry : loadLocale(locale)) {
            const std::string& value = entry.second;
            if (value.find("MacBook") != std::string::npos || std::regex_search(value, wholeMac)) {
                if (!offenders.empty()) {
                    offenders += ", ";
                }
                offenders += std::string(locale) + ":" + entry.first;
            }
        }
    }
    CHECK_EQ(offenders, std::string());
}

TEST(strings_keys_use_identifier_characters)
{
    static const std::regex keyPattern(R"([A-Za-z0-9._]+)");
    std::string offenders;
    for (const char* locale : {"en-US", "pt-BR"}) {
        for (const auto& entry : loadLocale(locale)) {
            if (!std::regex_match(entry.first, keyPattern)) {
                if (!offenders.empty()) {
                    offenders += ", ";
                }
                offenders += std::string(locale) + ":" + entry.first;
            }
        }
    }
    CHECK_EQ(offenders, std::string());
}

TEST(strings_dropped_keys_absent)
{
    // macOS-only keys: permission rows, the brightness step and the unused presenceUnavailable.
    static const char* const droppedKeys[] = {
        "hardwareKeys.brightnessStep",
        "hardwareKeys.requestPermission",
        "hardwareKeys.openAccessibility",
        "hardwareKeys.accessibility",
        "hardwareKeys.inputMonitoring",
        "hardwareKeys.granted",
        "hardwareKeys.notGranted",
        "hardwareKeys.requestInputMonitoring",
        "hardwareKeys.openInputMonitoring",
        "hardwareKeys.status.inputMonitoringRequired",
        "hardwareKeys.status.permissionRequired",
        "hardwareKeys.status.permissionRevoked",
        "presenceUnavailable",
        // The low light presence line of the popup was removed with the flyout presence row. The sensor presence
        // line reuses flyout.presence.detected, absent and off (see strings_sensor_presence_keys_exist_in_both_locales).
        "flyout.presence.lowlight",
    };
    std::string offenders;
    for (const char* locale : {"en-US", "pt-BR"}) {
        const Entries entries = loadLocale(locale);
        for (const char* key : droppedKeys) {
            if (entries.find(key) != entries.end()) {
                if (!offenders.empty()) {
                    offenders += ", ";
                }
                offenders += std::string(locale) + ":" + key;
            }
        }
    }
    CHECK_EQ(offenders, std::string());
}

TEST(strings_no_key_is_also_a_scope)
{
    // RESW dotted keys become resource paths, so "a" and "a.b" together fail PRI278.
    // Entries are sorted, so keys under "<key>." start at lower_bound.
    std::string offenders;
    for (const char* locale : {"en-US", "pt-BR"}) {
        const Entries entries = loadLocale(locale);
        for (const auto& leaf : entries) {
            const std::string scope = leaf.first + ".";
            const auto child = entries.lower_bound(scope);
            if (child != entries.end() && child->first.compare(0, scope.size(), scope) == 0) {
                if (!offenders.empty()) {
                    offenders += ", ";
                }
                offenders += std::string(locale) + ":" + leaf.first + " is a scope of " + child->first;
            }
        }
    }
    CHECK_EQ(offenders, std::string());
}

TEST(strings_pt_br_avoids_ajustes)
{
    // "Ajustes" is Apple wording; Windows pt-BR uses "Configura" plus the UTF-8 bytes for c-cedilla and o-tilde, then "es".
    std::string offenders;
    for (const auto& entry : loadLocale("pt-BR")) {
        if (entry.second.find("Ajustes") != std::string::npos) {
            if (!offenders.empty()) {
                offenders += ", ";
            }
            offenders += entry.first;
        }
    }
    CHECK_EQ(offenders, std::string());
}

TEST(strings_windows_overrides)
{
    struct Override {
        const char* key;
        const char* en;
        const char* pt;
    };
    // The pt-BR settings title is written as byte escapes so the UTF-8 bytes do not depend on the source encoding.
    static const Override overrides[] = {
        {"settings.title", "Settings", "Configura\xc3\xa7\xc3\xb5"
                                 "es"},
        {"quit", "Quit", "Sair"},
        {"launch", "Start when I sign in", "Iniciar ao entrar no Windows"},
    };
    const Entries en = loadLocale("en-US");
    const Entries pt = loadLocale("pt-BR");
    for (const auto& override : overrides) {
        const auto enIt = en.find(override.key);
        const auto ptIt = pt.find(override.key);
        const std::string enValue = enIt == en.end() ? std::string("<missing>") : enIt->second;
        const std::string ptValue = ptIt == pt.end() ? std::string("<missing>") : ptIt->second;
        CHECK_EQ(enValue, std::string(override.en));
        CHECK_EQ(ptValue, std::string(override.pt));
    }
}

TEST(strings_sensors_keys_exist_in_both_locales)
{
    // Keys of the Sensors page and the Add sensor dialog. Some are passed to helpers or returned by
    // connectionErrorKey, where the source scan above does not see them, so they are listed here too.
    static const char* const required[] = {
        "settings.tab.sensors",
        "sensors.server.title",
        "sensors.server.toggle",
        "sensors.address",
        "sensors.port",
        "sensors.user",
        "sensors.password.label",
        "sensors.password.saved",
        "sensors.tls.toggle",
        "sensors.tls.notice",
        "sensors.test.button",
        "sensors.test.testing",
        "sensors.test.success",
        "sensors.server.remove",
        "sensors.state.off",
        "sensors.state.connecting",
        "sensors.state.connected",
        "sensors.state.disconnected",
        "sensors.error.unreachable",
        "sensors.error.hostNotFound",
        "sensors.error.tlsUntrusted",
        "sensors.error.tlsFailed",
        "sensors.error.auth",
        "sensors.error.rejected",
        "sensors.error.subscribeDenied",
        "sensors.error.protocol",
        "sensors.error.closed",
        "sensors.invalid.address",
        "sensors.invalid.port",
        "sensors.needAddress",
        "sensors.list.title",
        "sensors.empty",
        "sensors.add.open",
        "sensors.rename",
        "sensors.remove.button",
        "sensors.cancel",
        "sensors.kind.number",
        "sensors.kind.boolean",
        "sensors.value.present",
        "sensors.value.absent",
        "sensors.value.waiting",
        "sensors.value.offline",
        "sensors.value.invalid",
        "sensors.received.none",
        "sensors.received.seconds",
        "sensors.received.minutes",
        "sensors.remove.confirm.title",
        "sensors.remove.confirm.brightness",
        "sensors.remove.confirm.presence",
        "sensors.add.title",
        "sensors.add.confirm",
        "sensors.add.search",
        "sensors.add.topics",
        "sensors.add.typeTopic",
        "sensors.add.topic",
        "sensors.add.field",
        "sensors.add.type",
        "sensors.add.name",
        "sensors.add.present",
        "sensors.add.absent",
        "sensors.add.availability",
        "sensors.add.current",
        "sensors.add.truncated",
        "sensors.add.listing",
        "sensors.add.refused",
        "ambient.sensor.edit",
        "sensorPoint.editTitle",
        "sensors.password.saveFailed",
    };
    std::string offenders;
    for (const char* locale : {"en-US", "pt-BR"}) {
        const Entries entries = loadLocale(locale);
        for (const char* key : required) {
            const auto found = entries.find(key);
            if (found == entries.end() || isBlank(found->second)) {
                if (!offenders.empty()) {
                    offenders += ", ";
                }
                offenders += std::string(locale) + ":" + key;
            }
        }
    }
    CHECK_EQ(offenders, std::string());
}

TEST(strings_sensor_presence_keys_exist_in_both_locales)
{
    // Keys that Platform/SensorStatusText.cpp returns, and the monitor card, popup and keep awake keys of the sensor
    // sources. The source scan does not see keys returned from Platform, so they are listed here.
    static const char* const required[] = {
        "flyout.followsSensor",
        "flyout.sensorHeld",
        "flyout.sensorWaiting",
        "flyout.sensorFallbackLaptop",
        "flyout.sensorFallbackManual",
        "flyout.presence.detected",
        "flyout.presence.absent",
        "flyout.presence.waiting",
        "flyout.presence.off",
        "flyout.presence.unknown",
        "flyout.presence.noSensor",
        "flyout.presence.serverDisconnected",
        "flyout.presence.sensorOffline",
        "flyout.presence.sensorWaiting",
        "flyout.presence.sensorInvalid",
        "cameraStatus.suspended_sensor_present",
        "keepAwake.status.awaitingSensor",
        "keepAwake.status.awaitingBoth",
    };
    std::string offenders;
    for (const char* locale : {"en-US", "pt-BR"}) {
        const Entries entries = loadLocale(locale);
        for (const char* key : required) {
            const auto found = entries.find(key);
            if (found == entries.end() || isBlank(found->second)) {
                if (!offenders.empty()) {
                    offenders += ", ";
                }
                offenders += std::string(locale) + ":" + key;
            }
        }
    }
    CHECK_EQ(offenders, std::string());
}

TEST(strings_ambient_and_sensor_keys_returned_by_helpers_exist_in_both_locales)
{
    // Keys the Automatic brightness page takes from helper functions (status, notice and unavailable keys, and the
    // sensor status keys of Platform/SensorStatusText.cpp). The source scan does not see them, so they are listed here.
    static const char* const required[] = {
        "ambient.sensorStatus.notConfigured",
        "ambient.sensorStatus.following",
        "ambient.sensorStatus.calibrating",
        "ambient.status.uncalibrated",
        "ambient.status.eligible",
        "ambient.status.unsupported",
        "ambient.status.unstable",
        "ambient.unavailable.noBuiltInDisplay",
        "ambient.unavailable.brightnessNotAdjustable",
        "ambient.unavailable.apiUnavailable",
        "ambient.unavailable.displayOffline",
        "ambient.unavailable.unknown",
        "calibration.notice.builtInUnreadable",
        "calibration.notice.builtInWriteFailed",
        "calibration.notice.builtInUnavailable",
        "calibration.notice.autoUnknown",
        "calibration.notice.autoNotChanged",
        "calibration.notice.recoveryFailed",
        "calibration.notice.protectionActive",
        "calibration.notice.monitorRecoveryGaveUp",
    };
    std::string offenders;
    for (const char* locale : {"en-US", "pt-BR"}) {
        const Entries entries = loadLocale(locale);
        for (const char* key : required) {
            const auto found = entries.find(key);
            if (found == entries.end() || isBlank(found->second)) {
                if (!offenders.empty()) {
                    offenders += ", ";
                }
                offenders += std::string(locale) + ":" + key;
            }
        }
    }
    CHECK_EQ(offenders, std::string());
}

TEST(strings_keys_advanced_page_keys_exist_in_both_locales)
{
    // Keys read by the Advanced page (inference device). Each must have a non-blank value in both locales.
    static const char* const advancedKeys[] = {
        "settings.tab.advanced",
        "inference.title",
        "inference.help",
        "inference.discreteHelp",
        "inference.auto",
        "inference.cpu",
        "inference.kind.integrated",
        "inference.kind.discrete",
        "inference.missing",
        "inference.inUse",
        "inference.notDecided",
        "inference.notice.unavailable",
        "inference.notice.failed",
    };
    std::string offenders;
    for (const char* locale : {"en-US", "pt-BR"}) {
        const Entries entries = loadLocale(locale);
        for (const char* key : advancedKeys) {
            const auto found = entries.find(key);
            if (found == entries.end() || isBlank(found->second)) {
                if (!offenders.empty()) {
                    offenders += ", ";
                }
                offenders += std::string(locale) + ":" + key;
            }
        }
    }
    CHECK_EQ(offenders, std::string());
}
