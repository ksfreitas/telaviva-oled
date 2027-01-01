#pragma once
// The rules for the Home Assistant access token that the host applies: which token goes with which address, the in-memory
// copy of one address's stored token, when that copy is dropped, and the erase of a token whose address is no longer used.
// The store is behind ISensorTokenStore, so the rules are testable without Credential Manager. No windows.h here.
#include "SensorSettings.h"
#include "SensorTokenStore.h"

#include <optional>
#include <string>

namespace telaviva {

class SensorTokenCache {
public:
    // store must outlive the cache.
    explicit SensorTokenCache(const ISensorTokenStore& store);

    // What the store holds for one address: the cached read when the cache holds that address, otherwise a fresh read.
    SensorTokenStatus status(const std::string& url);

    // The stored token of one address, with the status it was read with. The cache holds one address at a time.
    SensorTokenRead read(const std::string& url);

    // The token the session uses for a server: the stored token of its address while the server is on, and an empty token
    // when it is off. A disabled server reads nothing from the store.
    std::string tokenFor(const SensorServerSettings& server);

    // Stores the token for one address and caches it. False for an empty token, or when the store refuses it; the cache
    // is then unchanged.
    bool save(const std::string& url, const std::string& token);

    // Erases the stored token that the change from previous to updated leaves unused (see tokenToErase), and drops the
    // cached copy when it is that address.
    void serverChanged(const SensorServerSettings& previous, const SensorServerSettings& updated);

    // Drops the cached copy. The store keeps its tokens.
    void forget();

private:
    struct Cached {
        std::string url;
        SensorTokenRead read;
    };

    const ISensorTokenStore& store_;
    std::optional<Cached> cache_;
};

}  // namespace telaviva
