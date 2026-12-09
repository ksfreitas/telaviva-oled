#include "TestHarness.h"

#include "../Platform/MonitorHandles.h"

#include <cstdint>
#include <string>
#include <unordered_map>

using telaviva::MonitorHandles;

namespace {

constexpr MonitorHandles::Handle kPrimary = 0x9999;
constexpr MonitorHandles::Handle kKnown = 0x1000;
constexpr MonitorHandles::Handle kOther = 0x2000;

bool alwaysValid(MonitorHandles::Handle)
{
    return true;
}

bool neverValid(MonitorHandles::Handle)
{
    return false;
}

}  // namespace

TEST(osd_monitor_handles_known_id_gives_its_handle)
{
    MonitorHandles handles;
    handles.replace({{"monitor-1", kKnown}});
    CHECK_EQ(handles.resolve("monitor-1", alwaysValid, kPrimary), kKnown);
}

TEST(osd_monitor_handles_unknown_id_gives_primary)
{
    MonitorHandles handles;
    handles.replace({{"monitor-1", kKnown}});
    CHECK_EQ(handles.resolve("monitor-2", alwaysValid, kPrimary), kPrimary);
}

TEST(osd_monitor_handles_zero_handle_gives_primary)
{
    MonitorHandles handles;
    handles.replace({{"monitor-1", MonitorHandles::Handle{0}}});
    CHECK_EQ(handles.resolve("monitor-1", alwaysValid, kPrimary), kPrimary);
}

TEST(osd_monitor_handles_stale_handle_gives_primary)
{
    MonitorHandles handles;
    handles.replace({{"monitor-1", kKnown}});
    CHECK_EQ(handles.resolve("monitor-1", neverValid, kPrimary), kPrimary);

    // The validity check gets the stored handle, not the id.
    MonitorHandles::Handle asked = 0;
    const auto recordAndReject = [&asked](MonitorHandles::Handle handle) {
        asked = handle;
        return false;
    };
    CHECK_EQ(handles.resolve("monitor-1", recordAndReject, kPrimary), kPrimary);
    CHECK_EQ(asked, kKnown);
}

TEST(osd_monitor_handles_replace_swaps_the_whole_map)
{
    MonitorHandles handles;
    handles.replace({{"monitor-1", kKnown}});
    handles.replace({{"monitor-2", kOther}});

    // The first map is gone, not merged.
    CHECK_EQ(handles.resolve("monitor-1", alwaysValid, kPrimary), kPrimary);
    CHECK_EQ(handles.resolve("monitor-2", alwaysValid, kPrimary), kOther);
}
