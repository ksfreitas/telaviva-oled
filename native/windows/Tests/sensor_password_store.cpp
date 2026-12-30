#include "TestHarness.h"

#include "Platform/SensorPasswordStore.h"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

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

}  // namespace

TEST(sensor_password_store_round_trips_a_password_as_utf8)
{
    const SensorPasswordStore store(kTestPrefix);
    const EntryGuard guard(store, kHost, kPort);

    CHECK(!store.load(kHost, kPort).has_value());
    const std::string password = "p\xc3\xa4ss\xe2\x82\xac" "word";  // "pässword" with a euro sign
    CHECK(store.save(kHost, kPort, password));
    const std::optional<std::string> loaded = store.load(kHost, kPort);
    CHECK(loaded.has_value());
    if (loaded) {
        CHECK(*loaded == password);
    }

    // Saving again replaces the password.
    CHECK(store.save(kHost, kPort, "second"));
    const std::optional<std::string> replaced = store.load(kHost, kPort);
    CHECK(replaced.has_value() && *replaced == "second");

    CHECK(store.erase(kHost, kPort));
    CHECK(!store.load(kHost, kPort).has_value());
    // Erasing an entry that is already gone still counts as erased.
    CHECK(store.erase(kHost, kPort));
}

TEST(sensor_password_store_accepts_512_bytes_and_refuses_more)
{
    const SensorPasswordStore store(kTestPrefix);
    const EntryGuard guard(store, kHost, kPort);

    const std::string limit(512, 'x');
    CHECK(store.save(kHost, kPort, limit));
    const std::optional<std::string> loaded = store.load(kHost, kPort);
    CHECK(loaded.has_value() && loaded->size() == std::size_t{512});

    // A refused save leaves the stored password as it was.
    CHECK(!store.save(kHost, kPort, std::string(513, 'y')));
    const std::optional<std::string> kept = store.load(kHost, kPort);
    CHECK(kept.has_value() && *kept == limit);
}

TEST(sensor_password_store_keys_each_entry_by_host_and_port)
{
    const SensorPasswordStore store(kTestPrefix);
    const EntryGuard guard(store, kHost, kPort);
    const EntryGuard otherPort(store, kHost, static_cast<uint16_t>(kPort + 1));

    CHECK(store.save(kHost, kPort, "first"));
    // Another port or another host never sees this password.
    CHECK(!store.load(kHost, static_cast<uint16_t>(kPort + 1)).has_value());
    CHECK(!store.load("other-sensor-store.invalid", kPort).has_value());
    const std::optional<std::string> loaded = store.load(kHost, kPort);
    CHECK(loaded.has_value() && *loaded == "first");
}

TEST(sensor_password_store_empty_password_round_trips)
{
    const SensorPasswordStore store(kTestPrefix);
    const EntryGuard guard(store, kHost, kPort);

    CHECK(store.save(kHost, kPort, std::string()));
    const std::optional<std::string> loaded = store.load(kHost, kPort);
    CHECK(loaded.has_value() && loaded->empty());
}

TEST(sensor_password_store_target_name_is_prefix_host_and_port)
{
    const SensorPasswordStore store(kTestPrefix);
    CHECK(store.targetName("192.168.1.10", 1883) == "TelaVivaOLEDTest/mqtt/192.168.1.10:1883");

    // The product default is the documented prefix.
    const SensorPasswordStore product;
    CHECK(product.targetName("192.168.1.10", 8883) == "TelaVivaOLED/mqtt/192.168.1.10:8883");
}
