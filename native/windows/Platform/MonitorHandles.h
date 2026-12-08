#pragma once
// Monitor ids mapped to the OS monitor handles that the OSD last saw. Handle is HMONITOR
// carried as an integer, so this header stays free of Windows headers. The map is mutex guarded,
// so replace and resolve may run on different threads.
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>

namespace telaviva {

class MonitorHandles {
public:
    using Handle = std::uintptr_t;

    // Replaces the whole map.
    void replace(std::unordered_map<std::string, Handle> byId);

    // A known id with a non-zero handle for which isValid(handle) is true gives that handle.
    // An unknown id, a zero handle or an invalid handle gives primary.
    Handle resolve(const std::string& id, const std::function<bool(Handle)>& isValid, Handle primary) const;

private:
    mutable std::mutex mutex_;
    std::unordered_map<std::string, Handle> byId_;
};

}  // namespace telaviva
