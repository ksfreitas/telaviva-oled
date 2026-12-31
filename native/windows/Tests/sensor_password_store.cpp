#include <windows.h>
#include <wincred.h>

#include "TestHarness.h"

#include "Platform/SensorPasswordStore.h"

#include <cstddef>
#include <cstdint>
#include <string>

using telaviva::SensorPasswordRead;
using telaviva::SensorPasswordStatus;
using telaviva::SensorPasswordStore;

namespace {

// Test-only prefix, so the tests never touch the product's entries.
const char* const kTestPrefix = "TelaVivaOLEDTest/mqtt";
const char* const kHost = "test-sensor-store.invalid";
constexpr uint16_t kPort = 18830;

// Removes an entry when the test leaves its scope, including after a failed check.
class EntryGuard {
public:
    EntryGuard(const SensorPasswordStore& store, const std::string& host, uint16_t port)
        : store_(store), host_(host), port_(port)
    {
        store_.erase(host_, port_);
    }
    ~EntryGuard() { store_.erase(host_, port_); }

    EntryGuard(const EntryGuard&) = delete;
    EntryGuard& operator=(const EntryGuard&) = delete;

private:
    const SensorPasswordStore& store_;
    std::string host_;
    uint16_t port_;
};

// Writes a generic credential under the store's target name with a blob the store itself would refuse. The
// target name is ASCII in these tests, so each byte is widened as it is.
bool writeRawEntry(const SensorPasswordStore& store, const std::string& host, uint16_t port, const std::string& blob)
{
    std::wstring target;
    for (const char c : store.targetName(host, port)) {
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

TEST(sensor_password_store_round_trips_a_password_as_utf8)
{
    const SensorPasswordStore store(kTestPrefix);
    const EntryGuard guard(store, kHost, kPort);

    CHECK(store.load(kHost, kPort).status == SensorPasswordStatus::Absent);
    const std::string password = "p\xc3\xa4ss\xe2\x82\xac" "word";  // "pässword" with a euro sign
    CHECK(store.save(kHost, kPort, password));
    const SensorPasswordRead loaded = store.load(kHost, kPort);
    CHECK(loaded.status == SensorPasswordStatus::Present);
    CHECK(loaded.password == password);

    // Saving again replaces the password.
    CHECK(store.save(kHost, kPort, "second"));
    const SensorPasswordRead replaced = store.load(kHost, kPort);
    CHECK(replaced.status == SensorPasswordStatus::Present && replaced.password == "second");

    CHECK(store.erase(kHost, kPort));
    CHECK(store.load(kHost, kPort).status == SensorPasswordStatus::Absent);
    // Erasing an entry that is already gone still counts as erased.
    CHECK(store.erase(kHost, kPort));
}

TEST(sensor_password_store_accepts_512_bytes_and_refuses_more)
{
    const SensorPasswordStore store(kTestPrefix);
    const EntryGuard guard(store, kHost, kPort);

    const std::string limit(512, 'x');
    CHECK(store.save(kHost, kPort, limit));
    const SensorPasswordRead loaded = store.load(kHost, kPort);
    CHECK(loaded.status == SensorPasswordStatus::Present && loaded.password.size() == std::size_t{512});

    // A refused save leaves the stored password as it was.
    CHECK(!store.save(kHost, kPort, std::string(513, 'y')));
    const SensorPasswordRead kept = store.load(kHost, kPort);
    CHECK(kept.status == SensorPasswordStatus::Present && kept.password == limit);
}

TEST(sensor_password_store_keys_each_entry_by_host_and_port)
{
    const SensorPasswordStore store(kTestPrefix);
    const EntryGuard guard(store, kHost, kPort);
    const EntryGuard otherPort(store, kHost, static_cast<uint16_t>(kPort + 1));

    CHECK(store.save(kHost, kPort, "first"));
    // Another port or another host never sees this password.
    CHECK(store.load(kHost, static_cast<uint16_t>(kPort + 1)).status == SensorPasswordStatus::Absent);
    CHECK(store.load("other-sensor-store.invalid", kPort).status == SensorPasswordStatus::Absent);
    const SensorPasswordRead loaded = store.load(kHost, kPort);
    CHECK(loaded.status == SensorPasswordStatus::Present && loaded.password == "first");
}

TEST(sensor_password_store_empty_password_round_trips)
{
    const SensorPasswordStore store(kTestPrefix);
    const EntryGuard guard(store, kHost, kPort);

    CHECK(store.save(kHost, kPort, std::string()));
    const SensorPasswordRead loaded = store.load(kHost, kPort);
    CHECK(loaded.status == SensorPasswordStatus::Present && loaded.password.empty());
}

TEST(sensor_password_store_reports_an_oversized_entry_as_unreadable)
{
    const SensorPasswordStore store(kTestPrefix);
    const EntryGuard guard(store, kHost, kPort);

    // The store never writes more than 512 bytes, so an entry this large was written by something else.
    CHECK(writeRawEntry(store, kHost, kPort, std::string(600, 'z')));
    const SensorPasswordRead read = store.load(kHost, kPort);
    CHECK(read.status == SensorPasswordStatus::Unreadable);
    CHECK(read.password.empty());

    // The unreadable entry is still an entry: a new password replaces it and reads back as present.
    CHECK(store.save(kHost, kPort, "fresh"));
    const SensorPasswordRead replaced = store.load(kHost, kPort);
    CHECK(replaced.status == SensorPasswordStatus::Present && replaced.password == "fresh");
}

TEST(sensor_password_store_reports_a_failed_read_as_unreadable)
{
    const SensorPasswordStore store(kTestPrefix);
    // A target name longer than the credential store accepts fails to read with an error other than "not found".
    // Nothing is written, so there is no entry to clean up.
    const std::string longHost(40000, 'h');
    const SensorPasswordRead read = store.load(longHost, kPort);
    CHECK(read.status == SensorPasswordStatus::Unreadable);
    CHECK(read.password.empty());
}

TEST(sensor_password_store_target_name_is_prefix_host_and_port)
{
    const SensorPasswordStore store(kTestPrefix);
    CHECK(store.targetName("192.168.1.10", 1883) == "TelaVivaOLEDTest/mqtt/192.168.1.10:1883");

    // The product default is the documented prefix.
    const SensorPasswordStore product;
    CHECK(product.targetName("192.168.1.10", 8883) == "TelaVivaOLED/mqtt/192.168.1.10:8883");
}
