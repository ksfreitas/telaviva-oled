#include "SessionLocker.h"

#include <windows.h>

#pragma comment(lib, "user32.lib")

namespace telaviva {

bool WorkStationLocker::lock()
{
    // LockWorkStation returns nonzero when the request was made and zero when it was not.
    return LockWorkStation() != FALSE;
}

}  // namespace telaviva
