#include "GrayConversion.h"

#include <algorithm>
#include <limits>

namespace telaviva {

namespace {

// a * b into product. False when the product does not fit in size_t.
bool checkedMul(std::size_t a, std::size_t b, std::size_t& product)
{
    if (a != 0 && b > std::numeric_limits<std::size_t>::max() / a) {
        return false;
    }
    product = a * b;
    return true;
}

// a + b into sum. False when the sum does not fit in size_t.
bool checkedAdd(std::size_t a, std::size_t b, std::size_t& sum)
{
    if (a > std::numeric_limits<std::size_t>::max() - b) {
        return false;
    }
    sum = a + b;
    return true;
}

// Pixel count of a frame. False when a side is not positive or the count does not fit in size_t.
bool pixelCountOf(int width, int height, std::size_t& pixels)
{
    if (width <= 0 || height <= 0) {
        return false;
    }
    return checkedMul(static_cast<std::size_t>(width), static_cast<std::size_t>(height), pixels);
}

// True when the source is present and holds at least the bytes the layout needs.
bool hasBytes(const uint8_t* src, std::size_t srcBytes, std::size_t needed)
{
    return src != nullptr && srcBytes >= needed;
}

// The little-endian 16-bit sample at index i of a tightly packed buffer.
uint32_t sampleAt(const uint8_t* src, std::size_t i)
{
    return static_cast<uint32_t>(src[2 * i]) | (static_cast<uint32_t>(src[2 * i + 1]) << 8);
}

// Number of bits needed to write value. Zero for zero.
int bitLength(uint32_t value)
{
    int bits = 0;
    while (value != 0) {
        ++bits;
        value >>= 1;
    }
    return bits;
}

}  // namespace

bool gray16ToGray8(const uint8_t* src, std::size_t srcBytes, int width, int height, std::vector<uint8_t>& out)
{
    std::size_t pixels = 0;
    std::size_t needed = 0;
    if (!pixelCountOf(width, height, pixels) || !checkedMul(pixels, std::size_t{2}, needed) ||
        !hasBytes(src, srcBytes, needed)) {
        return false;
    }

    // The largest sample sets the shift. A 16-bit frame keeps its high byte; 10 and 12 bit frames fill the 8-bit range.
    uint32_t maxSample = 0;
    for (std::size_t i = 0; i < pixels; ++i) {
        maxSample = std::max(maxSample, sampleAt(src, i));
    }
    const int shift = std::max(0, bitLength(maxSample) - 8);

    out.resize(pixels);
    for (std::size_t i = 0; i < pixels; ++i) {
        const uint32_t value = std::min<uint32_t>(sampleAt(src, i) >> shift, 255u);
        out[i] = static_cast<uint8_t>(value);
    }
    return true;
}

bool nv12ToGray8(const uint8_t* src, std::size_t srcBytes, int width, int height, std::vector<uint8_t>& out)
{
    std::size_t pixels = 0;
    if (!pixelCountOf(width, height, pixels)) {
        return false;
    }
    // One chroma row per two luma rows, rounded up, each as wide as the luma row.
    const std::size_t chromaRows = (static_cast<std::size_t>(height) + 1) / 2;
    std::size_t chromaBytes = 0;
    std::size_t needed = 0;
    if (!checkedMul(static_cast<std::size_t>(width), chromaRows, chromaBytes) ||
        !checkedAdd(pixels, chromaBytes, needed) || !hasBytes(src, srcBytes, needed)) {
        return false;
    }

    out.assign(src, src + pixels);
    return true;
}

bool yuy2ToGray8(const uint8_t* src, std::size_t srcBytes, int width, int height, std::vector<uint8_t>& out)
{
    std::size_t pixels = 0;
    std::size_t needed = 0;
    if (!pixelCountOf(width, height, pixels) || !checkedMul(pixels, std::size_t{2}, needed) ||
        !hasBytes(src, srcBytes, needed)) {
        return false;
    }

    out.resize(pixels);
    for (std::size_t i = 0; i < pixels; ++i) {
        out[i] = src[2 * i];
    }
    return true;
}

bool gray8Copy(const uint8_t* src, std::size_t srcBytes, int width, int height, std::vector<uint8_t>& out)
{
    std::size_t pixels = 0;
    if (!pixelCountOf(width, height, pixels) || !hasBytes(src, srcBytes, pixels)) {
        return false;
    }

    out.assign(src, src + pixels);
    return true;
}

}  // namespace telaviva
