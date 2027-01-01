#include "TestHarness.h"

#include "Platform/SensorTokenCache.h"

#include <map>
#include <set>
#include <string>
#include <vector>

using telaviva::SensorServerSettings;
using telaviva::SensorTokenCache;
using telaviva::SensorTokenRead;
using telaviva::SensorTokenStatus;

namespace {

const char* const kAddressA = "http://homeassistant.local:8123";
const char* const kAddressB = "https://homeassistant.example";

// An in-memory store that records every call, so the tests can see which addresses were read, written and erased.
class FakeTokenStore final : public telaviva::ISensorTokenStore {
public:
    bool save(const std::string& url, const std::string& token) const override
    {
        saves.push_back(url);
        if (refuseSaves) {
            return false;
        }
        entries[url] = token;
        return true;
    }

    SensorTokenRead load(const std::string& url) const override
    {
        loads.push_back(url);
        SensorTokenRead read;
        if (unreadable.count(url) != 0) {
            read.status = SensorTokenStatus::Unreadable;
        } else if (entries.count(url) != 0) {
            read.status = SensorTokenStatus::Present;
            read.token = entries[url];
        }
        return read;
    }

    bool erase(const std::string& url) const override
    {
        erases.push_back(url);
        entries.erase(url);
        return true;
    }

    int loadsOf(const std::string& url) const
    {
        int count = 0;
        for (const std::string& loaded : loads) {
            count += loaded == url ? 1 : 0;
        }
        return count;
    }

    mutable std::map<std::string, std::string> entries;
    mutable std::vector<std::string> loads;
    mutable std::vector<std::string> saves;
    mutable std::vector<std::string> erases;
    std::set<std::string> unreadable;
    bool refuseSaves = false;
};

SensorServerSettings serverAt(const std::string& url, bool enabled)
{
    SensorServerSettings server;
    server.enabled = enabled;
    server.url = url;
    return server;
}

}  // namespace

TEST(sensor_token_cache_token_of_address_a_is_not_offered_to_server_b)
{
    FakeTokenStore store;
    SensorTokenCache cache(store);
    CHECK(cache.save(kAddressA, "token-a"));

    // Server B is published: its token comes from B's own entry, which is absent, and nothing is read for A.
    const std::string token = cache.tokenFor(serverAt(kAddressB, true));
    CHECK(token.empty());
    CHECK_EQ(store.loadsOf(kAddressA), 0);
    CHECK_EQ(store.loadsOf(kAddressB), 1);
}

TEST(sensor_token_cache_address_change_erases_the_old_token)
{
    FakeTokenStore store;
    SensorTokenCache cache(store);
    CHECK(cache.save(kAddressA, "token-a"));

    cache.serverChanged(serverAt(kAddressA, true), serverAt(kAddressB, true));
    CHECK_EQ(store.erases.size(), std::size_t{1});
    CHECK(store.erases.size() == 1 && store.erases[0] == kAddressA);
    // The old address has no entry afterwards, so a read of it finds nothing.
    CHECK(cache.read(kAddressA).status == SensorTokenStatus::Absent);
}

TEST(sensor_token_cache_server_removal_erases_its_token)
{
    FakeTokenStore store;
    SensorTokenCache cache(store);
    CHECK(cache.save(kAddressA, "token-a"));

    // Removing the server clears its address, which counts as a change of address.
    cache.serverChanged(serverAt(kAddressA, true), serverAt("", false));
    CHECK(store.erases.size() == 1 && store.erases[0] == kAddressA);
    CHECK(cache.read(kAddressA).status == SensorTokenStatus::Absent);
}

TEST(sensor_token_cache_unchanged_address_erases_nothing)
{
    FakeTokenStore store;
    SensorTokenCache cache(store);
    CHECK(cache.save(kAddressA, "token-a"));

    cache.serverChanged(serverAt(kAddressA, true), serverAt(kAddressA, false));
    CHECK(store.erases.empty());
    CHECK(cache.read(kAddressA).token == "token-a");
}

TEST(sensor_token_cache_disabled_server_gets_no_token_and_no_read)
{
    FakeTokenStore store;
    store.entries[kAddressA] = "token-a";
    SensorTokenCache cache(store);

    CHECK(cache.tokenFor(serverAt(kAddressA, false)).empty());
    CHECK(store.loads.empty());
    // Once the server is on, its token is read and used.
    CHECK(cache.tokenFor(serverAt(kAddressA, true)) == "token-a");
}

TEST(sensor_token_cache_save_during_a_pending_read_gives_the_new_token)
{
    FakeTokenStore store;
    SensorTokenCache cache(store);

    // The first read finds nothing, and the cache keeps that answer.
    CHECK(cache.read(kAddressA).status == SensorTokenStatus::Absent);
    CHECK(cache.save(kAddressA, "token-new"));

    // The saved token replaces the cached absence at once, without a second read from the store.
    const SensorTokenRead read = cache.read(kAddressA);
    CHECK(read.status == SensorTokenStatus::Present && read.token == "token-new");
    CHECK_EQ(store.loadsOf(kAddressA), 1);
}

TEST(sensor_token_cache_erase_drops_the_cached_copy)
{
    FakeTokenStore store;
    SensorTokenCache cache(store);
    CHECK(cache.save(kAddressA, "token-a"));
    // The saved token is cached, so this read needs no store read.
    CHECK(cache.read(kAddressA).token == "token-a");
    CHECK_EQ(store.loadsOf(kAddressA), 0);

    cache.serverChanged(serverAt(kAddressA, true), serverAt(kAddressB, true));
    // A read after the erase goes back to the store, which has no entry any more.
    CHECK(cache.read(kAddressA).status == SensorTokenStatus::Absent);
    CHECK_EQ(store.loadsOf(kAddressA), 1);
}

TEST(sensor_token_cache_forget_keeps_the_store_and_rereads_it)
{
    FakeTokenStore store;
    SensorTokenCache cache(store);
    CHECK(cache.save(kAddressA, "token-a"));

    cache.forget();
    CHECK(store.erases.empty());
    CHECK(cache.read(kAddressA).token == "token-a");
    CHECK_EQ(store.loadsOf(kAddressA), 1);
}

TEST(sensor_token_cache_empty_or_refused_save_changes_nothing)
{
    FakeTokenStore store;
    SensorTokenCache cache(store);
    CHECK(cache.save(kAddressA, "token-a"));

    // An empty token is never stored and never reaches the store.
    CHECK(!cache.save(kAddressA, ""));
    CHECK_EQ(store.saves.size(), std::size_t{1});

    // A refused write keeps the cached token as it was.
    store.refuseSaves = true;
    CHECK(!cache.save(kAddressA, "token-b"));
    CHECK(cache.read(kAddressA).token == "token-a");
    CHECK_EQ(store.loadsOf(kAddressA), 0);
}

TEST(sensor_token_cache_reports_an_unreadable_entry)
{
    FakeTokenStore store;
    store.unreadable.insert(kAddressA);
    SensorTokenCache cache(store);

    CHECK(cache.status(kAddressA) == SensorTokenStatus::Unreadable);
    CHECK(cache.tokenFor(serverAt(kAddressA, true)).empty());
}
