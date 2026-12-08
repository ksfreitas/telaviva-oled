#include "UpdatePreferences.h"

#include <windows.h>

#include <utility>

#pragma comment(lib, "Advapi32.lib")

namespace telaviva {

namespace {

constexpr wchar_t kAutoCheckValue[] = L"AutoUpdateCheck";
constexpr wchar_t kLastAttemptValue[] = L"LastUpdateAttempt";

}  // namespace

RegistryUpdatePreferences::RegistryUpdatePreferences(std::wstring keyPath) : keyPath_(std::move(keyPath)) {}

bool RegistryUpdatePreferences::autoCheckEnabled() const
{
    DWORD value = 0;
    DWORD bytes = static_cast<DWORD>(sizeof(value));
    const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, keyPath_.c_str(), kAutoCheckValue, RRF_RT_REG_DWORD,
                                        nullptr, &value, &bytes);
    // Never stored: on, so every user who upgrades starts with the check enabled.
    if (status == ERROR_FILE_NOT_FOUND) {
        return true;
    }
    // Any other failure reads as off, so a switch that cannot be read never sends a request.
    return status == ERROR_SUCCESS && value != 0;
}

bool RegistryUpdatePreferences::setAutoCheckEnabled(bool enabled)
{
    const DWORD value = static_cast<DWORD>(enabled ? 1 : 0);
    // A failed write leaves the switch as it was; the caller learns of it from the return value.
    return RegSetKeyValueW(HKEY_CURRENT_USER, keyPath_.c_str(), kAutoCheckValue, REG_DWORD, &value,
                           static_cast<DWORD>(sizeof(value))) == ERROR_SUCCESS;
}

std::optional<std::int64_t> RegistryUpdatePreferences::lastAttemptUnixSeconds() const
{
    std::int64_t seconds = 0;
    DWORD bytes = static_cast<DWORD>(sizeof(seconds));
    const LSTATUS status = RegGetValueW(HKEY_CURRENT_USER, keyPath_.c_str(), kLastAttemptValue, RRF_RT_REG_QWORD,
                                        nullptr, &seconds, &bytes);
    if (status != ERROR_SUCCESS) {
        return std::nullopt;
    }
    return seconds;
}

bool RegistryUpdatePreferences::setLastAttemptUnixSeconds(std::int64_t seconds)
{
    // A failed write leaves the previous attempt in place; the caller learns of it from the return value and
    // does not send the request.
    return RegSetKeyValueW(HKEY_CURRENT_USER, keyPath_.c_str(), kLastAttemptValue, REG_QWORD, &seconds,
                           static_cast<DWORD>(sizeof(seconds))) == ERROR_SUCCESS;
}

}  // namespace telaviva
