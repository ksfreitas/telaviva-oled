#include "TestHarness.h"

#include "Platform/InfraredProbe.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace {

// A width x height frame with the given row stride. value(x, y) fills the visible pixels, padding fills the rest.
template <typename Value>
std::vector<uint8_t> makeFrame(int width, int height, int stride, Value value, uint8_t padding = 0)
{
    std::vector<uint8_t> pixels(static_cast<std::size_t>(stride) * static_cast<std::size_t>(height), padding);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const std::size_t index = static_cast<std::size_t>(y) * static_cast<std::size_t>(stride) +
                                      static_cast<std::size_t>(x);
            pixels[index] = value(x, y);
        }
    }
    return pixels;
}

}  // namespace

TEST(infrared_probe_mean_of_uniform_frame)
{
    const std::vector<uint8_t> pixels = makeFrame(10, 10, 10, [](int, int) { return static_cast<uint8_t>(50); });
    CHECK_EQ(telaviva::meanOf(pixels, 10, 10, 10), 50.0);
}

TEST(infrared_probe_mean_ignores_stride_padding)
{
    // Stride 16 for a 10 pixel row: the six padding bytes per row are 255 and must not count.
    const std::vector<uint8_t> pixels =
        makeFrame(10, 10, 16, [](int, int) { return static_cast<uint8_t>(50); }, static_cast<uint8_t>(255));
    CHECK_EQ(telaviva::meanOf(pixels, 10, 10, 16), 50.0);
}

TEST(infrared_probe_mean_follows_the_64_point_grid)
{
    // A 128 pixel frame is sampled every second pixel, so only the even columns count. They are all 0 here,
    // while the odd columns, which the grid skips, are 255.
    const std::vector<uint8_t> pixels = makeFrame(128, 128, 128, [](int x, int) {
        return static_cast<uint8_t>(x % 2 == 0 ? 0 : 255);
    });
    CHECK_EQ(telaviva::meanOf(pixels, 128, 128, 128), 0.0);
    CHECK_EQ(telaviva::saturatedFraction(pixels, 128, 128, 128), 0.0);
}

TEST(infrared_probe_mean_rejects_invalid_frames)
{
    const std::vector<uint8_t> pixels = makeFrame(10, 10, 10, [](int, int) { return static_cast<uint8_t>(50); });
    // Stride below the width.
    CHECK_EQ(telaviva::meanOf(pixels, 10, 10, 9), 0.0);
    // Fewer bytes than stride * height.
    const std::vector<uint8_t> shortBuffer(50, static_cast<uint8_t>(50));
    CHECK_EQ(telaviva::meanOf(shortBuffer, 10, 10, 10), 0.0);
}

TEST(infrared_probe_saturated_fraction_at_zero_partial_and_one)
{
    const std::vector<uint8_t> dark = makeFrame(10, 10, 10, [](int, int) { return static_cast<uint8_t>(0); });
    CHECK_EQ(telaviva::saturatedFraction(dark, 10, 10, 10), 0.0);

    // Half the rows are at 250, which counts, and half at 249, which does not.
    const std::vector<uint8_t> half = makeFrame(10, 10, 10, [](int, int y) {
        return static_cast<uint8_t>(y < 5 ? 250 : 249);
    });
    CHECK_EQ(telaviva::saturatedFraction(half, 10, 10, 10), 0.5);

    const std::vector<uint8_t> bright = makeFrame(10, 10, 10, [](int, int) { return static_cast<uint8_t>(255); });
    CHECK_EQ(telaviva::saturatedFraction(bright, 10, 10, 10), 1.0);
}

TEST(infrared_probe_stretch_maps_p2_and_p98_to_zero_and_255)
{
    // Half the frame at 100 and half at 200: the 2nd percentile is 100 and the 98th is 200.
    const std::vector<uint8_t> pixels = makeFrame(10, 10, 10, [](int, int y) {
        return static_cast<uint8_t>(y < 5 ? 100 : 200);
    });
    const std::vector<uint8_t> out = telaviva::percentileStretch(pixels, 10, 10, 10);
    CHECK_EQ(out.size(), std::size_t{ 100 });
    CHECK_EQ(static_cast<int>(out.front()), 0);
    CHECK_EQ(static_cast<int>(out.back()), 255);
}

TEST(infrared_probe_stretch_scales_values_between_the_percentiles)
{
    // 40 pixels at 100, 20 at 150 and 40 at 200. The percentiles are 100 and 200, so 150 maps to 128.
    const std::vector<uint8_t> pixels = makeFrame(10, 10, 10, [](int, int y) {
        if (y < 4) {
            return static_cast<uint8_t>(100);
        }
        return static_cast<uint8_t>(y < 6 ? 150 : 200);
    });
    const std::vector<uint8_t> out = telaviva::percentileStretch(pixels, 10, 10, 10);
    CHECK_EQ(static_cast<int>(out[40]), 128);
    CHECK_EQ(static_cast<int>(out[0]), 0);
    CHECK_EQ(static_cast<int>(out[99]), 255);
}

TEST(infrared_probe_stretch_keeps_flat_frame_unchanged)
{
    // Stride 5 for a 3 pixel row: the copy must be tight and keep the flat value.
    const std::vector<uint8_t> pixels = makeFrame(3, 3, 5, [](int, int) { return static_cast<uint8_t>(77); });
    const std::vector<uint8_t> expected(9, static_cast<uint8_t>(77));
    const std::vector<uint8_t> out = telaviva::percentileStretch(pixels, 3, 3, 5);
    CHECK(out == expected);
}

TEST(infrared_probe_stretch_honors_stride)
{
    // Width 4, stride 6, padding 200. The padding must not move the percentiles: the visible pixels hold 10 and 30.
    const std::vector<uint8_t> pixels = makeFrame(4, 2, 6, [](int x, int) {
        return static_cast<uint8_t>(x < 2 ? 10 : 30);
    }, static_cast<uint8_t>(200));
    const std::vector<uint8_t> expected = { 0, 0, 255, 255, 0, 0, 255, 255 };
    const std::vector<uint8_t> out = telaviva::percentileStretch(pixels, 4, 2, 6);
    CHECK(out == expected);
}

TEST(infrared_probe_stretch_rejects_invalid_frame)
{
    const std::vector<uint8_t> empty;
    CHECK(telaviva::percentileStretch(empty, 10, 10, 10).empty());
}

TEST(infrared_probe_summary_counts_and_text)
{
    telaviva::ProbeSummary summary;
    summary.add(telaviva::ProbeStatus::Present);
    summary.add(telaviva::ProbeStatus::Present);
    summary.add(telaviva::ProbeStatus::Present);
    summary.add(telaviva::ProbeStatus::Absent);
    summary.add(telaviva::ProbeStatus::Unusable);
    summary.add(telaviva::ProbeStatus::Error);

    CHECK_EQ(summary.samples, std::size_t{ 6 });
    CHECK_EQ(summary.present, std::size_t{ 3 });
    CHECK_EQ(summary.absent, std::size_t{ 1 });
    CHECK_EQ(summary.unusable, std::size_t{ 1 });
    CHECK_EQ(summary.error, std::size_t{ 1 });

    const std::string text = summary.toText();
    CHECK(text.find("samples: 6\n") != std::string::npos);
    CHECK(text.find("present: 3 (50.0%)\n") != std::string::npos);
    CHECK(text.find("absent: 1 (16.7%)\n") != std::string::npos);
    CHECK(text.find("unusable: 1 (16.7%)\n") != std::string::npos);
    CHECK(text.find("error: 1 (16.7%)\n") != std::string::npos);
}

TEST(infrared_probe_summary_text_without_samples)
{
    const telaviva::ProbeSummary summary{};
    const std::string text = summary.toText();
    CHECK(text.find("samples: 0\n") != std::string::npos);
    CHECK(text.find("present: 0 (0.0%)\n") != std::string::npos);
    CHECK(text.find("error: 0 (0.0%)\n") != std::string::npos);
}

TEST(infrared_probe_parse_preprocessing_accepts_the_two_names)
{
    telaviva::ProbePreprocessing value = telaviva::ProbePreprocessing::Stretch;
    CHECK(telaviva::parseProbePreprocessing("replicate", value));
    CHECK(value == telaviva::ProbePreprocessing::Replicate);

    CHECK(telaviva::parseProbePreprocessing("stretch", value));
    CHECK(value == telaviva::ProbePreprocessing::Stretch);
}

TEST(infrared_probe_parse_preprocessing_rejects_other_text)
{
    telaviva::ProbePreprocessing value = telaviva::ProbePreprocessing::Stretch;
    CHECK(!telaviva::parseProbePreprocessing("Stretch", value));
    CHECK(!telaviva::parseProbePreprocessing("", value));
    CHECK(!telaviva::parseProbePreprocessing("bilinear", value));
    CHECK(!telaviva::parseProbePreprocessing("replicate ", value));
    CHECK(value == telaviva::ProbePreprocessing::Stretch);
}
