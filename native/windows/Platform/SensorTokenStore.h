#pragma once
// Home Assistant access token in Windows Credential Manager (contracts.md, Stored token): a generic credential,
// persisted on this computer, whose target is "<prefix>/<normalized address>". The address is part of the key, so a
// token is never offered to another server. No windows.h here.
#include <cstdint>
#include <string>

namespace telaviva {

// What the store holds for one server.
enum class SensorTokenStatus {
    // No entry for the server: the read failed with ERROR_NOT_FOUND.
    Absent,
    // An entry whose token can be read.
    Present,
    // An entry the store cannot give back: any other read failure, or a stored blob over 2048 bytes.
    Unreadable,
};

struct SensorTokenRead {
    SensorTokenStatus status = SensorTokenStatus::Absent;
    // The stored token when the status is Present. Empty otherwise.
    std::string token;
};

class SensorTokenStore {
public:
    // The default prefix is the product's. Tests pass their own, so they never touch real entries.
    explicit SensorTokenStore(std::string prefix = "TelaVivaOLED/homeassistant");

    // Stores the token for one normalized address. False when it is over 2048 UTF-8 bytes or the store refuses it. Nothing
    // is erased before the write, so a refused write keeps the entry it would have replaced.
    bool save(const std::string& url, const std::string& token) const;

    // What the store holds for one address: see SensorTokenStatus.
    SensorTokenRead load(const std::string& url) const;

    // Removes the entry. True when it is gone afterwards, whether it existed or not.
    bool erase(const std::string& url) const;

    // The credential target name for one address, UTF-8. Exposed for tests.
    std::string targetName(const std::string& url) const;

private:
    std::string prefix_;
};

}  // namespace telaviva
