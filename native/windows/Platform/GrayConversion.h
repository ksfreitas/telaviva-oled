#pragma once
// Pure conversions from the infrared sample layouts to Gray8, with no WinRT, so they can be tested without a device.
// Each source is tightly packed (no row padding). Each conversion writes width * height bytes to out. Every function
// returns false, and leaves out unchanged, for a width or height that is not positive, a size that does not fit in
// size_t, a null source, or a source shorter than its layout needs.
#include <cstddef>
#include <cstdint>
#include <vector>

namespace telaviva {

// Little-endian 16-bit samples. The shift comes from the largest sample of the frame: shift = max(0, bitLength(max) - 8).
// A right-aligned 10 or 12 bit sensor is therefore scaled to the 8-bit range, and a left-aligned 16-bit sensor keeps
// its high byte.
bool gray16ToGray8(const uint8_t* src, std::size_t srcBytes, int width, int height, std::vector<uint8_t>& out);

// The Y plane, which is the first width * height bytes. The chroma rows after it must be present too, so the source
// holds at least width * height + width * ((height + 1) / 2) bytes.
bool nv12ToGray8(const uint8_t* src, std::size_t srcBytes, int width, int height, std::vector<uint8_t>& out);

// The even byte of each two-byte pair, which is the luma of YUY2. The source holds at least width * height * 2 bytes.
bool yuy2ToGray8(const uint8_t* src, std::size_t srcBytes, int width, int height, std::vector<uint8_t>& out);

// The Gray8 bytes as they are. The source holds at least width * height bytes.
bool gray8Copy(const uint8_t* src, std::size_t srcBytes, int width, int height, std::vector<uint8_t>& out);

}  // namespace telaviva
