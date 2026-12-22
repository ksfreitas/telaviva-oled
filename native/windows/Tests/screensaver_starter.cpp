#include "TestHarness.h"

#include "Platform/ScreensaverStarter.h"

#include <cstddef>
#include <optional>
#include <set>
#include <string>
#include <vector>

using telaviva::CompositeScreensaverProbe;
using telaviva::IScreensaverConfigReader;
using telaviva::IScreensaverOs;
using telaviva::IScreensaverProbe;
using telaviva::SaverStart;
using telaviva::ScreensaverConfig;
using telaviva::ScreensaverStarter;
using telaviva::blankSaverCommandLine;

namespace {

constexpr wchar_t kSystemDirectory[] = L"C:\\Windows\\System32";
constexpr wchar_t kBlankSaver[] = L"C:\\Windows\\System32\\scrnsave.scr";

// Returns a fixed config, as read from the registry in production.
struct FixedConfigReader final : IScreensaverConfigReader {
    ScreensaverConfig config;

    ScreensaverConfig read() override { return config; }
};

// Records every call. Paths listed in existing answer fileExists with true.
struct FakeScreensaverOs final : IScreensaverOs {
    std::set<std::wstring> existing;
    std::vector<std::wstring> queries;
    std::vector<std::wstring> launches;
    bool postResult = true;
    bool launchResult = true;
    bool processAlive = false;
    int posts = 0;

    bool postScreensaveCommand() override
    {
        ++posts;
        return postResult;
    }

    bool fileExists(const std::wstring& path) override
    {
        queries.push_back(path);
        return existing.count(path) != 0;
    }

    std::wstring systemDirectory() override { return kSystemDirectory; }

    bool launchBlank(const std::wstring& scrPath) override
    {
        launches.push_back(scrPath);
        return launchResult;
    }

    bool ownedProcessAlive() override { return processAlive; }
};

// Answers from a field the test sets. std::nullopt simulates a failed SPI query.
struct ScriptedProbe final : IScreensaverProbe {
    std::optional<bool> answer = false;

    std::optional<bool> isRunning() override { return answer; }
};

// Names the start result, since SaverStart has no operator<< for the test harness.
std::string startName(SaverStart start)
{
    return start == SaverStart::Requested ? "requested" : "unavailable";
}

// Names the composite answer, since std::optional<bool> has no operator<< for the test harness.
std::string probeName(std::optional<bool> value)
{
    if (!value.has_value()) {
        return "nullopt";
    }
    return *value ? "true" : "false";
}

SaverStart runStart(const ScreensaverConfig& config, FakeScreensaverOs& os)
{
    FixedConfigReader reader;
    reader.config = config;
    ScreensaverStarter starter(reader, os);
    return starter.start();
}

ScreensaverConfig configured(const std::wstring& path)
{
    ScreensaverConfig config;
    config.active = true;
    config.path = path;
    return config;
}

// Builds the composite probe over the given SPI answer and owned-process state.
std::string compositeAnswer(std::optional<bool> spi, bool processAlive)
{
    ScriptedProbe probe;
    probe.answer = spi;
    FakeScreensaverOs os;
    os.processAlive = processAlive;
    CompositeScreensaverProbe composite(probe, os);
    return probeName(composite.isRunning());
}

}  // namespace

TEST(screensaver_starter_configured_saver_is_posted_once)
{
    FakeScreensaverOs os;
    os.existing.insert(L"C:\\Savers\\Mine.scr");

    CHECK_EQ(startName(runStart(configured(L"C:\\Savers\\Mine.scr"), os)), std::string("requested"));
    CHECK_EQ(os.posts, 1);
    CHECK_EQ(os.launches.size(), std::size_t{0});
}

TEST(screensaver_starter_relative_saver_name_resolves_against_system_directory)
{
    FakeScreensaverOs os;
    os.existing.insert(L"C:\\Windows\\System32\\Mystify.scr");

    CHECK_EQ(startName(runStart(configured(L"Mystify.scr"), os)), std::string("requested"));
    CHECK_EQ(os.posts, 1);
    CHECK_EQ(os.launches.size(), std::size_t{0});
    CHECK(!os.queries.empty() && os.queries.front() == L"C:\\Windows\\System32\\Mystify.scr");
}

TEST(screensaver_starter_no_configured_saver_launches_blank)
{
    FakeScreensaverOs os;
    os.existing.insert(kBlankSaver);

    // No SCRNSAVE.EXE at all: the config is inactive with an empty path.
    CHECK_EQ(startName(runStart(ScreensaverConfig{}, os)), std::string("requested"));
    CHECK_EQ(os.posts, 0);
    CHECK_EQ(os.launches.size(), std::size_t{1});
    CHECK(!os.launches.empty() && os.launches.front() == kBlankSaver);
}

TEST(screensaver_starter_inactive_setting_launches_blank_despite_existing_file)
{
    FakeScreensaverOs os;
    os.existing.insert(L"C:\\Savers\\Mine.scr");
    os.existing.insert(kBlankSaver);
    ScreensaverConfig config = configured(L"C:\\Savers\\Mine.scr");
    config.active = false;

    CHECK_EQ(startName(runStart(config, os)), std::string("requested"));
    CHECK_EQ(os.posts, 0);
    CHECK_EQ(os.launches.size(), std::size_t{1});
    CHECK(!os.launches.empty() && os.launches.front() == kBlankSaver);
}

TEST(screensaver_starter_missing_configured_file_launches_blank)
{
    FakeScreensaverOs os;
    os.existing.insert(kBlankSaver);

    CHECK_EQ(startName(runStart(configured(L"C:\\Savers\\Gone.scr"), os)), std::string("requested"));
    CHECK_EQ(os.posts, 0);
    CHECK_EQ(os.launches.size(), std::size_t{1});
    CHECK(!os.launches.empty() && os.launches.front() == kBlankSaver);
}

TEST(screensaver_starter_missing_blank_saver_is_unavailable)
{
    FakeScreensaverOs os;

    CHECK_EQ(startName(runStart(ScreensaverConfig{}, os)), std::string("unavailable"));
    CHECK_EQ(os.posts, 0);
    CHECK_EQ(os.launches.size(), std::size_t{0});
}

TEST(screensaver_starter_post_failure_is_unavailable)
{
    FakeScreensaverOs os;
    os.existing.insert(L"C:\\Savers\\Mine.scr");
    os.postResult = false;

    CHECK_EQ(startName(runStart(configured(L"C:\\Savers\\Mine.scr"), os)), std::string("unavailable"));
    CHECK_EQ(os.posts, 1);
    CHECK_EQ(os.launches.size(), std::size_t{0});
}

TEST(screensaver_starter_launch_failure_is_unavailable)
{
    FakeScreensaverOs os;
    os.existing.insert(kBlankSaver);
    os.launchResult = false;

    CHECK_EQ(startName(runStart(ScreensaverConfig{}, os)), std::string("unavailable"));
    CHECK_EQ(os.posts, 0);
    CHECK_EQ(os.launches.size(), std::size_t{1});
}

TEST(screensaver_probe_spi_true_is_running)
{
    CHECK_EQ(compositeAnswer(true, false), std::string("true"));
}

TEST(screensaver_probe_spi_false_with_owned_process_alive_is_running)
{
    CHECK_EQ(compositeAnswer(false, true), std::string("true"));
}

TEST(screensaver_probe_spi_false_after_owned_process_exit_is_not_running)
{
    CHECK_EQ(compositeAnswer(false, false), std::string("false"));
}

TEST(screensaver_probe_spi_failure_without_owned_process_is_unknown)
{
    CHECK_EQ(compositeAnswer(std::nullopt, false), std::string("nullopt"));
}

TEST(screensaver_probe_spi_failure_with_owned_process_alive_is_running)
{
    CHECK_EQ(compositeAnswer(std::nullopt, true), std::string("true"));
}

TEST(screensaver_starter_blank_command_line_quotes_path_and_adds_switch)
{
    CHECK(blankSaverCommandLine(kBlankSaver) == L"\"C:\\Windows\\System32\\scrnsave.scr\" /s");
}
