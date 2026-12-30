#pragma once
// MQTT sensor password in Windows Credential Manager (contracts.md, Stored password): a generic
// credential, persisted on this computer, whose target is "<prefix>/<host>:<port>". The host and
// the port are part of the key, so a password is never offered to another server. No windows.h here.
#include <cstdint>
#include <optional>
#include <string>

namespace telaviva {

class SensorPasswordStore {
public:
    // The default prefix is the product's. Tests pass their own, so they never touch real entries.
    explicit SensorPasswordStore(std::string prefix = "TelaVivaOLED/mqtt");

    // Stores the password for one server. False when it is over 512 UTF-8 bytes or the store refuses it.
    bool save(const std::string& host, uint16_t port, const std::string& password) const;

    // The stored password, or nullopt when there is none or the store refuses to read it.
    std::optional<std::string> load(const std::string& host, uint16_t port) const;

    // Removes the entry. True when it is gone afterwards, whether it existed or not.
    bool erase(const std::string& host, uint16_t port) const;

    // The credential target name for one server, UTF-8. Exposed for tests.
    std::string targetName(const std::string& host, uint16_t port) const;

private:
    std::string prefix_;
};

}  // namespace telaviva
