#include "SensorTokenCache.h"

namespace telaviva {

SensorTokenCache::SensorTokenCache(const ISensorTokenStore& store) : store_(store) {}

SensorTokenStatus SensorTokenCache::status(const std::string& url)
{
    return read(url).status;
}

SensorTokenRead SensorTokenCache::read(const std::string& url)
{
    if (!cache_ || cache_->url != url) {
        cache_ = Cached{ url, store_.load(url) };
    }
    return cache_->read;
}

std::string SensorTokenCache::tokenFor(const SensorServerSettings& server)
{
    return server.enabled ? read(server.url).token : std::string();
}

bool SensorTokenCache::save(const std::string& url, const std::string& token)
{
    if (token.empty() || !store_.save(url, token)) {
        return false;
    }
    cache_ = Cached{ url, SensorTokenRead{ SensorTokenStatus::Present, token } };
    return true;
}

void SensorTokenCache::serverChanged(const SensorServerSettings& previous, const SensorServerSettings& updated)
{
    const std::optional<std::string> url = tokenToErase(previous, updated);
    if (!url) {
        return;
    }
    store_.erase(*url);
    if (cache_ && cache_->url == *url) {
        cache_.reset();
    }
}

void SensorTokenCache::forget()
{
    cache_.reset();
}

}  // namespace telaviva
