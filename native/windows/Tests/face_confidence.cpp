#include "TestHarness.h"

#include "Platform/FaceConfidence.h"

#include <optional>

TEST(face_confidence_constants_match_the_slider_range)
{
    CHECK_EQ(telaviva::kFaceConfidenceMinPercent, 30);
    CHECK_EQ(telaviva::kFaceConfidenceMaxPercent, 90);
    CHECK_EQ(telaviva::kFaceConfidenceStepPercent, 5);
    CHECK_EQ(telaviva::kFaceConfidenceDefaultPercent, 50);
}

TEST(face_confidence_fraction_is_percent_over_100)
{
    CHECK_EQ(telaviva::faceConfidenceFraction(50), 0.5f);
    CHECK_EQ(telaviva::faceConfidenceFraction(30), 0.3f);
    CHECK_EQ(telaviva::faceConfidenceFraction(90), 0.9f);
}

TEST(face_confidence_reading_floors_to_whole_percent)
{
    // 0.648 * 100 is 64.8, so the reading is 64.
    CHECK_EQ(telaviva::faceReadingPercent(0.648).value_or(-1), 64);
    // 0.65f is stored as 0.64999997..., and the 0.001 margin keeps the reading at 65.
    CHECK_EQ(telaviva::faceReadingPercent(static_cast<double>(0.65f)).value_or(-1), 65);
    CHECK_EQ(telaviva::faceReadingPercent(0.0).value_or(-1), 0);
    CHECK_EQ(telaviva::faceReadingPercent(1.0).value_or(-1), 100);
}

TEST(face_confidence_reading_is_empty_without_a_value)
{
    CHECK(!telaviva::faceReadingPercent(std::nullopt).has_value());
}
