#pragma once
// MQTT sensor password in Windows Credential Manager (contracts.md, Stored password): a generic
// credential, persisted on this computer, whose target is "<prefix>/<host>:<port>". The host and
// the port are part of the key, so a password is never offered to another server. No windows.h here.
#include <cstdint>
#include <string>

namespace telaviva {

// What the store holds for one server.
enum class SensorPasswordStatus {
    // No entry for the server: the read failed with ERROR_NOT_FOUND.
    Absent,
    // An entry whose password can be read.
    Present,
    // An entry the store cannot give back: any other read failure, or a stored blob over 512 bytes.
    Unreadable,
};

struct SensorPasswordRead {
    SensorPasswordStatus status = SensorPasswordStatus::Absent;
    // The stored password when the status is Present. Empty otherwise.
    std::string password;
};

class SensorPasswordStore {
public:
    // The default prefix is the product's. Tests pass their own, so they never touch real entries.
    explicit SensorPasswordStore(std::string prefix = "TelaVivaOLED/mqtt");

    // Stores the password for one server. False when it is over 512 UTF-8 bytes or the store refuses it. Nothing is
    // erased before the write, so a refused write keeps the entry it would have replaced.
    bool save(const std::string& host, uint16_t port, const std::string& password) const;

    // What the store holds for one server: see SensorPasswordStatus.
    SensorPasswordRead load(const std::string& host, uint16_t port) const;

    // Removes the entry. True when it is gone afterwards, whether it existed or not.
    bool erase(const std::string& host, uint16_t port) const;

    // The credential target name for one server, UTF-8. Exposed for tests.
    std::string targetName(const std::string& host, uint16_t port) const;

private:
    std::string prefix_;
};

}  // namespace telaviva
