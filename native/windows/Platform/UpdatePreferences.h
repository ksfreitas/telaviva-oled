#pragma once
// The background update check's switch and last attempt time, as the scheduler reads and writes them.
// Production stores them in per-user registry values; tests use FakeUpdatePreferences (Tests/FakeUpdatePreferences.h).
#include <cstdint>
#include <optional>
#include <string>

namespace telaviva {

struct IUpdatePreferences {
    virtual ~IUpdatePreferences() = default;
    // The switch. A value that was never stored reads as on.
    virtual bool autoCheckEnabled() const = 0;
    // Returns true when the value is stored, false when the write failed. A failed write leaves the value as it was.
    virtual bool setAutoCheckEnabled(bool enabled) = 0;
    // When the last attempt started, in Unix seconds. It is stored before the request, so a restart does not repeat it.
    virtual std::optional<std::int64_t> lastAttemptUnixSeconds() const = 0;
    // Returns true when the value is stored, false when the write failed. A failed write leaves the value as it was.
    virtual bool setLastAttemptUnixSeconds(std::int64_t seconds) = 0;
};

// Per-user values under HKEY_CURRENT_USER\<keyPath>, accessed with the registry API:
//   AutoUpdateCheck    REG_DWORD: absent reads as on; any other read failure reads as off.
//   LastUpdateAttempt  REG_QWORD: Unix seconds; absent or wrong-typed reads as no attempt.
// The host chooses keyPath. It must not be the Run key: Task Manager lists every value under Run as a startup item.
class RegistryUpdatePreferences final : public IUpdatePreferences {
public:
    explicit RegistryUpdatePreferences(std::wstring keyPath);

    bool autoCheckEnabled() const override;
    bool setAutoCheckEnabled(bool enabled) override;
    std::optional<std::int64_t> lastAttemptUnixSeconds() const override;
    bool setLastAttemptUnixSeconds(std::int64_t seconds) override;

private:
    std::wstring keyPath_;
};

}  // namespace telaviva
