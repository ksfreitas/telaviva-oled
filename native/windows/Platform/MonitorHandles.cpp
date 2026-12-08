#include "MonitorHandles.h"

#include <mutex>

namespace telaviva {

void MonitorHandles::replace(std::unordered_map<std::string, Handle> byId)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        byId_.swap(byId);
    }
    // The previous map is destroyed here, outside the lock.
}

MonitorHandles::Handle MonitorHandles::resolve(const std::string& id,
    const std::function<bool(Handle)>& isValid, Handle primary) const
{
    Handle handle = 0;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        const auto found = byId_.find(id);
        if (found == byId_.end()) {
            return primary;
        }
        handle = found->second;
    }
    // isValid runs outside the lock, so it may call back into this object.
    if (handle == 0 || !isValid(handle)) {
        return primary;
    }
    return handle;
}

}  // namespace telaviva
