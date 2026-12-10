#include "TestHarness.h"

#include "Platform/GrayConversion.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace {

// Two bytes per sample, little-endian, as a 16-bit sensor delivers them.
std::vector<uint8_t> littleEndian(const std::vector<uint16_t>& samples)
{
    std::vector<uint8_t> bytes;
    for (const uint16_t sample : samples) {
        bytes.push_back(static_cast<uint8_t>(sample & 0xFFu));
        bytes.push_back(static_cast<uint8_t>(sample >> 8));
    }
    return bytes;
}

}  // namespace

TEST(gray_gray8_copy_keeps_pixels)
{
    // 3 wide, 2 high: even height, odd width.
    const std::vector<uint8_t> src = {1, 2, 3, 4, 5, 6};
    std::vector<uint8_t> out;
    CHECK(telaviva::gray8Copy(src.data(), src.size(), 3, 2, out));
    CHECK(out == src);
}

TEST(gray_gray8_copy_odd_height)
{
    // 2 wide, 3 high.
    const std::vector<uint8_t> src = {7, 8, 9, 10, 11, 12};
    std::vector<uint8_t> out;
    CHECK(telaviva::gray8Copy(src.data(), src.size(), 2, 3, out));
    CHECK(out == src);
}

TEST(gray_gray8_copy_short_buffer_fails)
{
    const std::vector<uint8_t> src = {1, 2, 3, 4, 5, 6};
    std::vector<uint8_t> out;
    CHECK(!telaviva::gray8Copy(src.data(), 5, 3, 2, out));
    CHECK(!telaviva::gray8Copy(nullptr, 6, 3, 2, out));
}

TEST(gray_nv12_takes_y_plane_of_odd_frame)
{
    // 3x3: nine luma bytes, then chroma of width * ((3 + 1) / 2) = 6 bytes, 15 in all.
    std::vector<uint8_t> src = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    for (int i = 0; i < 6; ++i) {
        src.push_back(static_cast<uint8_t>(100 + i));
    }
    std::vector<uint8_t> out;
    CHECK(telaviva::nv12ToGray8(src.data(), src.size(), 3, 3, out));
    const std::vector<uint8_t> expected = {1, 2, 3, 4, 5, 6, 7, 8, 9};
    CHECK(out == expected);
}

TEST(gray_nv12_requires_the_chroma_rows_too)
{
    // 2x3: six luma bytes, then chroma of 2 * ((3 + 1) / 2) = 4 bytes, 10 in all.
    const std::vector<uint8_t> src = {1, 2, 3, 4, 5, 6, 0x80, 0x80, 0x80, 0x80};
    std::vector<uint8_t> out;
    CHECK(!telaviva::nv12ToGray8(src.data(), 9, 2, 3, out));
    CHECK(telaviva::nv12ToGray8(src.data(), 10, 2, 3, out));
    const std::vector<uint8_t> expected = {1, 2, 3, 4, 5, 6};
    CHECK(out == expected);
}

TEST(gray_yuy2_takes_even_bytes_of_odd_frame)
{
    // 3x3: each pixel is a pair (luma, chroma), so 18 bytes. Luma is 10..18 at the even offsets.
    std::vector<uint8_t> src;
    for (int i = 0; i < 9; ++i) {
        src.push_back(static_cast<uint8_t>(10 + i));
        src.push_back(0x80);
    }
    std::vector<uint8_t> out;
    CHECK(telaviva::yuy2ToGray8(src.data(), src.size(), 3, 3, out));
    const std::vector<uint8_t> expected = {10, 11, 12, 13, 14, 15, 16, 17, 18};
    CHECK(out == expected);
    CHECK(!telaviva::yuy2ToGray8(src.data(), 17, 3, 3, out));
}

TEST(gray_gray16_right_aligned_10_bit_scales_to_full_range)
{
    // Largest sample 1023 has 10 bits, so the shift is 2.
    const std::vector<uint8_t> src = littleEndian({0, 512, 1023, 256});
    std::vector<uint8_t> out;
    CHECK(telaviva::gray16ToGray8(src.data(), src.size(), 2, 2, out));
    const std::vector<uint8_t> expected = {0, 128, 255, 64};
    CHECK(out == expected);
}

TEST(gray_gray16_odd_frame_scales_by_its_maximum)
{
    // 3x3 with samples 0, 100, ..., 800. The maximum 800 has 10 bits, so the shift is 2.
    std::vector<uint16_t> samples;
    for (int i = 0; i < 9; ++i) {
        samples.push_back(static_cast<uint16_t>(i * 100));
    }
    const std::vector<uint8_t> src = littleEndian(samples);
    std::vector<uint8_t> out;
    CHECK(telaviva::gray16ToGray8(src.data(), src.size(), 3, 3, out));
    const std::vector<uint8_t> expected = {0, 25, 50, 75, 100, 125, 150, 175, 200};
    CHECK(out == expected);
}

TEST(gray_gray16_12_bit_frame_scales_to_full_range)
{
    // Largest sample 4095 has 12 bits, so the shift is 4.
    const std::vector<uint8_t> src = littleEndian({4095, 2048, 0, 16});
    std::vector<uint8_t> out;
    CHECK(telaviva::gray16ToGray8(src.data(), src.size(), 2, 2, out));
    const std::vector<uint8_t> expected = {255, 128, 0, 1};
    CHECK(out == expected);
}

TEST(gray_gray16_left_aligned_keeps_high_byte)
{
    // Largest sample 0xFFFF has 16 bits, so the shift is 8 and each output is the high byte.
    const std::vector<uint8_t> src = littleEndian({0xABCD, 0x8000, 0xFFFF, 0x1200});
    std::vector<uint8_t> out;
    CHECK(telaviva::gray16ToGray8(src.data(), src.size(), 2, 2, out));
    const std::vector<uint8_t> expected = {0xAB, 0x80, 0xFF, 0x12};
    CHECK(out == expected);
}

TEST(gray_gray16_all_zero_frame_is_all_zero)
{
    const std::vector<uint8_t> src(12, 0);
    std::vector<uint8_t> out;
    CHECK(telaviva::gray16ToGray8(src.data(), src.size(), 2, 3, out));
    const std::vector<uint8_t> expected(6, 0);
    CHECK(out == expected);
}

TEST(gray_gray16_short_buffer_fails)
{
    // 2x2 needs eight bytes.
    const std::vector<uint8_t> src(8, 0);
    std::vector<uint8_t> out;
    CHECK(!telaviva::gray16ToGray8(src.data(), 7, 2, 2, out));
    CHECK(telaviva::gray16ToGray8(src.data(), 8, 2, 2, out));
}

TEST(gray_zero_and_negative_sizes_fail)
{
    const std::vector<uint8_t> src(16, 0);
    std::vector<uint8_t> out;
    CHECK(!telaviva::gray8Copy(src.data(), src.size(), 0, 2, out));
    CHECK(!telaviva::gray8Copy(src.data(), src.size(), 2, 0, out));
    CHECK(!telaviva::gray8Copy(src.data(), src.size(), -1, 2, out));
    CHECK(!telaviva::nv12ToGray8(src.data(), src.size(), 2, -2, out));
    CHECK(!telaviva::yuy2ToGray8(src.data(), src.size(), 0, 0, out));
    CHECK(!telaviva::gray16ToGray8(src.data(), src.size(), 2, 0, out));
}

TEST(gray_huge_sizes_fail_without_reading)
{
    const std::vector<uint8_t> src(4, 0);
    const int big = std::numeric_limits<int>::max();
    std::vector<uint8_t> out;
    CHECK(!telaviva::gray8Copy(src.data(), src.size(), big, big, out));
    CHECK(!telaviva::gray16ToGray8(src.data(), src.size(), big, big, out));
    CHECK(!telaviva::yuy2ToGray8(src.data(), src.size(), big, big, out));
    CHECK(!telaviva::nv12ToGray8(src.data(), src.size(), big, big, out));
}
