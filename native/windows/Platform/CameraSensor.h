#pragma once
// Sensor a camera session is opened on, and the pixel layout of the frames it delivers.
// Kept free of other project includes so both the camera seam and the failure facts can use it.

namespace telaviva {

// Color is the visible-light stream of a camera; Infrared is its infrared stream.
enum class CameraSensor { Color, Infrared };

// Bgra8 is four bytes per pixel in B, G, R, A order; Gray8 is one gray byte per pixel.
enum class PixelLayout { Bgra8, Gray8 };

// Infrared warm-up, in seconds from the open. Measured on the owner's Lenovo Performance camera (Phase 0):
// the first infrared frame arrives about 50 ms after the open and is dark (mean 10.7, below the usability
// bound of 12), because the illuminator is not lit yet. Frames from about 1.1 s on are lit (mean 23 to 43)
// and detect faces. Infrared frames inside this window are dropped without analysis.
inline constexpr double kInfraredWarmupSeconds = 0.8;

}  // namespace telaviva
