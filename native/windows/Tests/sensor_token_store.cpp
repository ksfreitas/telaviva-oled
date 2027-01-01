#include <windows.h>
#include <wincred.h>

#include "TestHarness.h"

#include "Platform/SensorTokenStore.h"

#include <cstddef>
#include <cstdint>
#include <string>

using telaviva::SensorTokenRead;
using telaviva::SensorTokenStatus;
using telaviva::SensorTokenStore;

namespace {

// Test-only prefix, so the tests never touch the product's entries.
const char* const kTestPrefix = "TelaVivaOLEDTest/homeassistant";
const char* const kUrl = "http://test-sensor-store.invalid:8123";

// Removes an entry when the test leaves its scope, including after a failed check.
class EntryGuard {
public:
    EntryGuard(const SensorTokenStore& store, const std::string& url) : store_(store), url_(url)
    {
        store_.erase(url_);
    }
    ~EntryGuard() { store_.erase(url_); }

    EntryGuard(const EntryGuard&) = delete;
    EntryGuard& operator=(const EntryGuard&) = delete;

private:
    const SensorTokenStore& store_;
    std::string url_;
};

// Writes a generic credential under the store's target name with a blob the store itself would refuse. The
// target name is ASCII in these tests, so each byte is widened as it is.
bool writeRawEntry(const SensorTokenStore& store, const std::string& url, const std::string& blob)
{
    std::wstring target;
    for (const char c : store.targetName(url)) {
        target.push_back(static_cast<wchar_t>(static_cast<unsigned char>(c)));
    }
    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = target.data();
    credential.CredentialBlobSize = static_cast<DWORD>(blob.size());
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(blob.data()));
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    return CredWriteW(&credential, 0) != FALSE;
}

}  // namespace

TEST(sensor_token_store_round_trips_a_token_as_utf8)
{
    const SensorTokenStore store(kTestPrefix);
    const EntryGuard guard(store, kUrl);

    CHECK(store.load(kUrl).status == SensorTokenStatus::Absent);
    const std::string token = "t\xc3\xb6" "ken\xe2\x82\xac";  // "tökenEuro" with a euro sign
    CHECK(store.save(kUrl, token));
    const SensorTokenRead loaded = store.load(kUrl);
    CHECK(loaded.status == SensorTokenStatus::Present);
    CHECK(loaded.token == token);

    // Saving again replaces the token.
    CHECK(store.save(kUrl, "second"));
    const SensorTokenRead replaced = store.load(kUrl);
    CHECK(replaced.status == SensorTokenStatus::Present && replaced.token == "second");

    CHECK(store.erase(kUrl));
    CHECK(store.load(kUrl).status == SensorTokenStatus::Absent);
    // Erasing an entry that is already gone still counts as erased.
    CHECK(store.erase(kUrl));
}

TEST(sensor_token_store_accepts_2048_bytes_and_refuses_more)
{
    const SensorTokenStore store(kTestPrefix);
    const EntryGuard guard(store, kUrl);

    const std::string limit(2048, 'x');
    CHECK(store.save(kUrl, limit));
    const SensorTokenRead loaded = store.load(kUrl);
    CHECK(loaded.status == SensorTokenStatus::Present && loaded.token.size() == std::size_t{2048});

    // A refused save leaves the stored token as it was.
    CHECK(!store.save(kUrl, std::string(2049, 'y')));
    const SensorTokenRead kept = store.load(kUrl);
    CHECK(kept.status == SensorTokenStatus::Present && kept.token == limit);
}

TEST(sensor_token_store_keys_each_entry_by_address)
{
    const SensorTokenStore store(kTestPrefix);
    const EntryGuard guard(store, kUrl);
    const EntryGuard otherAddress(store, "https://test-sensor-store.invalid:8123");

    CHECK(store.save(kUrl, "first"));
    // Another address, even with the same host, never sees this token.
    CHECK(store.load("https://test-sensor-store.invalid:8123").status == SensorTokenStatus::Absent);
    CHECK(store.load("http://other-sensor-store.invalid:8123").status == SensorTokenStatus::Absent);
    const SensorTokenRead loaded = store.load(kUrl);
    CHECK(loaded.status == SensorTokenStatus::Present && loaded.token == "first");
}

TEST(sensor_token_store_empty_token_round_trips)
{
    const SensorTokenStore store(kTestPrefix);
    const EntryGuard guard(store, kUrl);

    CHECK(store.save(kUrl, std::string()));
    const SensorTokenRead loaded = store.load(kUrl);
    CHECK(loaded.status == SensorTokenStatus::Present && loaded.token.empty());
}

TEST(sensor_token_store_reports_an_oversized_entry_as_unreadable)
{
    const SensorTokenStore store(kTestPrefix);
    const EntryGuard guard(store, kUrl);

    // The store never writes more than 2048 bytes, so an entry this large was written by something else.
    CHECK(writeRawEntry(store, kUrl, std::string(2100, 'z')));
    const SensorTokenRead read = store.load(kUrl);
    CHECK(read.status == SensorTokenStatus::Unreadable);
    CHECK(read.token.empty());

    // The unreadable entry is still an entry: a new token replaces it and reads back as present.
    CHECK(store.save(kUrl, "fresh"));
    const SensorTokenRead replaced = store.load(kUrl);
    CHECK(replaced.status == SensorTokenStatus::Present && replaced.token == "fresh");
}

TEST(sensor_token_store_reports_a_failed_read_as_unreadable)
{
    const SensorTokenStore store(kTestPrefix);
    // A target name longer than the credential store accepts fails to read with an error other than "not found".
    // Nothing is written, so there is no entry to clean up.
    const std::string longUrl(40000, 'h');
    const SensorTokenRead read = store.load(longUrl);
    CHECK(read.status == SensorTokenStatus::Unreadable);
    CHECK(read.token.empty());
}

TEST(sensor_token_store_target_name_is_prefix_and_address)
{
    const SensorTokenStore store(kTestPrefix);
    CHECK(store.targetName("http://192.168.1.10:8123") == "TelaVivaOLEDTest/homeassistant/http://192.168.1.10:8123");

    // The product default is the documented prefix.
    const SensorTokenStore product;
    CHECK(product.targetName("https://homeassistant.local") == "TelaVivaOLED/homeassistant/https://homeassistant.local");
}
