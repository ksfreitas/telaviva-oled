#pragma once
// Decides when the on-screen indicator (OSD) shows for a change. Pure policy with no OS
// headers, so the Tests project and portable builds can include it.
namespace telaviva {

// Where a change came from. Only Key presses on the hardware keys can show the OSD.
enum class OsdOrigin { Key, Popup, Follow, Adaptive, Protection };
enum class OsdFeature { Brightness, Volume, Mute };

// True only for origin Key, an external display, feature Volume or Mute, and volumeEnabled.
// Brightness is always false on Windows: the Windows shell has no brightness indicator.
bool osdShouldShow(OsdOrigin origin, OsdFeature feature, bool displayIsExternal, bool volumeEnabled);

}  // namespace telaviva
