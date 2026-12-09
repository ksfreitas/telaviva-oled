#pragma once
// Locks the interactive session on request. The interface has no Win32 types; the
// LockWorkStation backend is declared here by name only, and its Win32 calls live in
// SessionLocker.cpp, the only file that includes windows.h for this feature.

namespace telaviva {

struct ISessionLocker {
    virtual ~ISessionLocker() = default;
    // Starts the session lock. True when the OS accepted the request; false is a failure at once.
    // Confirmation arrives later as the WTS_SESSION_LOCK event, not from this call.
    virtual bool lock() = 0;
};

// Calls LockWorkStation. Runs on the interactive-session process only.
class WorkStationLocker final : public ISessionLocker {
public:
    bool lock() override;
};

}  // namespace telaviva
