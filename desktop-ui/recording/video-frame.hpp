#pragma once

#include <cstdint>

namespace recording {

struct Rational {
  int numerator, denominator;
};

// A complete top-down picture borrowed until the capture callback returns.
struct VideoFrame {
  const std::uint8_t* pixels;  // Byte-ordered BGRX, with the fourth byte unused.
  unsigned pitch, width, height;  // Pitch is in bytes. Dimensions are in pixels.
  Rational pixelAspect;
  Rational timeBase;  // Seconds per tick, fixed for the take.
  std::int64_t pts, duration;  // Emulated ticks since the start of the take, and ticks in this picture.
  double nominalFrameRate;  // Frames per second for container metadata.
};

}
