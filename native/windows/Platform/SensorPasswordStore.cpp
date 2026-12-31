#include "SensorPasswordStore.h"

#include <windows.h>
#include <wincred.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>

#pragma comment(lib, "Advapi32.lib")

namespace telaviva {

namespace {

// contracts.md: at most 512 UTF-8 bytes per password.
constexpr std::size_t kMaxPasswordBytes = 512;

std::wstring toWide(const std::string& text)
{
    if (text.empty()) {
        return std::wstring();
    }
    const int length = static_cast<int>(text.size());
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), length, nullptr, 0);
    if (size <= 0) {
        return std::wstring();
    }
    std::wstring wide(static_cast<std::size_t>(size), L'\0');
    if (MultiByteToWideChar(CP_UTF8, 0, text.data(), length, wide.data(), size) <= 0) {
        return std::wstring();
    }
    return wide;
}

// Frees a credential that CredReadW returned, on every exit path.
struct CredentialCloser {
    void operator()(PCREDENTIALW credential) const { CredFree(credential); }
};
using CredentialHandle = std::unique_ptr<CREDENTIALW, CredentialCloser>;

}  // namespace

SensorPasswordStore::SensorPasswordStore(std::string prefix) : prefix_(std::move(prefix)) {}

std::string SensorPasswordStore::targetName(const std::string& host, uint16_t port) const
{
    return prefix_ + "/" + host + ":" + std::to_string(port);
}

bool SensorPasswordStore::save(const std::string& host, uint16_t port, const std::string& password) const
{
    if (password.size() > kMaxPasswordBytes) {
        return false;
    }
    const std::wstring target = toWide(targetName(host, port));
    if (target.empty()) {
        return false;
    }

    CREDENTIALW credential{};
    credential.Type = CRED_TYPE_GENERIC;
    credential.TargetName = const_cast<LPWSTR>(target.c_str());
    credential.CredentialBlobSize = static_cast<DWORD>(password.size());
    credential.CredentialBlob = reinterpret_cast<LPBYTE>(const_cast<char*>(password.data()));
    credential.Persist = CRED_PERSIST_LOCAL_MACHINE;
    // CredWriteW copies the blob, so the local string only has to live for the call.
    return CredWriteW(&credential, 0) != FALSE;
}

SensorPasswordRead SensorPasswordStore::load(const std::string& host, uint16_t port) const
{
    SensorPasswordRead read;
    const std::wstring target = toWide(targetName(host, port));
    if (target.empty()) {
        read.status = SensorPasswordStatus::Unreadable;
        return read;
    }

    PCREDENTIALW raw = nullptr;
    if (!CredReadW(target.c_str(), CRED_TYPE_GENERIC, 0, &raw)) {
        // Only a missing entry is absent. Any other failure means the store did not give the entry back.
        read.status = GetLastError() == ERROR_NOT_FOUND ? SensorPasswordStatus::Absent : SensorPasswordStatus::Unreadable;
        return read;
    }
    const CredentialHandle credential(raw);

    if (credential->CredentialBlobSize > kMaxPasswordBytes) {
        read.status = SensorPasswordStatus::Unreadable;
        return read;
    }
    read.status = SensorPasswordStatus::Present;
    if (credential->CredentialBlobSize > 0 && credential->CredentialBlob != nullptr) {
        read.password.assign(reinterpret_cast<const char*>(credential->CredentialBlob), credential->CredentialBlobSize);
    }
    return read;
}

bool SensorPasswordStore::erase(const std::string& host, uint16_t port) const
{
    const std::wstring target = toWide(targetName(host, port));
    if (target.empty()) {
        return false;
    }
    if (CredDeleteW(target.c_str(), CRED_TYPE_GENERIC, 0)) {
        return true;
    }
    return GetLastError() == ERROR_NOT_FOUND;
}

}  // namespace telaviva
