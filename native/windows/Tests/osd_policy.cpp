#include "TestHarness.h"

#include "../Platform/OsdPolicy.h"

#include <array>
#include <initializer_list>

using telaviva::OsdFeature;
using telaviva::OsdOrigin;
using telaviva::osdShouldShow;

namespace {

const std::array<OsdOrigin, 5> kOrigins{OsdOrigin::Key, OsdOrigin::Popup, OsdOrigin::Follow, OsdOrigin::Adaptive,
                                        OsdOrigin::Protection};
const std::array<OsdFeature, 3> kFeatures{OsdFeature::Brightness, OsdFeature::Volume, OsdFeature::Mute};

}  // namespace

TEST(osd_policy_full_table_matches_the_rule)
{
    for (const OsdOrigin origin : kOrigins) {
        for (const OsdFeature feature : kFeatures) {
            for (const bool external : {false, true}) {
                for (const bool volumeEnabled : {false, true}) {
                    // Only origin Key, on an external display, for Volume or Mute, with volume on.
                    const bool expected = origin == OsdOrigin::Key && external && volumeEnabled &&
                                          feature != OsdFeature::Brightness;
                    CHECK_EQ(osdShouldShow(origin, feature, external, volumeEnabled), expected);
                }
            }
        }
    }
}

TEST(osd_policy_key_on_external_shows_volume_and_mute_when_enabled)
{
    CHECK(osdShouldShow(OsdOrigin::Key, OsdFeature::Volume, true, true));
    CHECK(osdShouldShow(OsdOrigin::Key, OsdFeature::Mute, true, true));
    CHECK(!osdShouldShow(OsdOrigin::Key, OsdFeature::Volume, true, false));
    CHECK(!osdShouldShow(OsdOrigin::Key, OsdFeature::Mute, true, false));
    CHECK(!osdShouldShow(OsdOrigin::Key, OsdFeature::Volume, false, true));
    CHECK(!osdShouldShow(OsdOrigin::Key, OsdFeature::Mute, false, true));
}

TEST(osd_policy_non_key_origins_never_show)
{
    for (const OsdOrigin origin : kOrigins) {
        if (origin == OsdOrigin::Key) {
            continue;
        }
        for (const OsdFeature feature : kFeatures) {
            CHECK(!osdShouldShow(origin, feature, true, true));
        }
    }
}

TEST(osd_policy_brightness_never_shows)
{
    for (const OsdOrigin origin : kOrigins) {
        for (const bool external : {false, true}) {
            for (const bool volumeEnabled : {false, true}) {
                CHECK(!osdShouldShow(origin, OsdFeature::Brightness, external, volumeEnabled));
            }
        }
    }
}
