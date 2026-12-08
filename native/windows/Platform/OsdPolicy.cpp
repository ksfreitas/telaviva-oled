#include "OsdPolicy.h"

namespace telaviva {

bool osdShouldShow(OsdOrigin origin, OsdFeature feature, bool displayIsExternal, bool volumeEnabled)
{
    if (origin != OsdOrigin::Key || !displayIsExternal || !volumeEnabled) {
        return false;
    }
    // Brightness has no indicator on Windows; only the volume and mute keys show one.
    return feature == OsdFeature::Volume || feature == OsdFeature::Mute;
}

}  // namespace telaviva
