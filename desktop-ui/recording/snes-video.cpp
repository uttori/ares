#include "snes-video.hpp"

#include <cmath>
#include <cstring>
#include <numeric>

namespace recording {

// Match the core's neutral palette expansion before frontend color adjustments.
static auto channel(unsigned value, unsigned luma) -> std::uint8_t {
  unsigned expanded = (value << 11) | (value << 6) | (value << 1) | (value >> 4);
  return (expanded * (luma + 1) / (luma ? 16 : 64)) >> 8;
}

auto SnesVideo::convert(const ares::SuperFamicom::NativeVideoFrame& field) -> VideoFrame {
  unsigned pictureHeight = field.lines * (field.interlace ? 2 : 1);
  unsigned pitch = field.width * 4;
  bool firstPicture = width != field.width || height != pictureHeight;
  if(firstPicture) {
    width = field.width;
    height = pictureHeight;
    pixels.resize(pitch * height);
  }

  for(unsigned y = 0; y < field.lines; y++) {
    auto row = field.pixels + y * field.pitch;
    unsigned line = y;
    if(field.interlace) line = 2*y + unsigned(field.odd);
    auto dst = pixels.data() + line * pitch;
    for(unsigned x = 0; x < width; x++) {
      auto color = row[x * field.step];
      auto brightness = (color >> 15) & 15;
      dst[4*x] = channel((color >> 10) & 31, brightness);
      dst[4*x+1] = channel((color >> 5) & 31, brightness);
      dst[4*x+2] = channel(color & 31, brightness);
      dst[4*x+3] = 0;
    }
    // Seed the other parity after a geometry change so the first picture is complete.
    if(field.interlace && firstPicture) std::memcpy(pixels.data() + (line ^ 1) * pitch, dst, pitch);
  }

  // Hires halves the width per dot, and interlace halves the height per line.
  Rational aspect = field.pal ? Rational{55, 43} : Rational{8, 7};
  aspect.numerator *= field.interlace ? 512 : 256;
  aspect.denominator *= width;
  int common = std::gcd(aspect.numerator, aspect.denominator);
  aspect = {aspect.numerator / common, aspect.denominator / common};

  // NTSC master frequency is an integer divided by 11. PAL master frequency is integral.
  int divisor = field.pal ? 1 : 11;
  Rational timeBase{divisor, int(std::llround(field.frequency * divisor))};
  double lines = field.pal ? 312 : 262;
  if(field.interlace) lines += 0.5;
  double ticks = 1364 * lines;
  if(!field.pal && !field.interlace) ticks -= 2;
  if(field.pal && field.interlace) ticks += 2;

  VideoFrame frame{pixels.data(), pitch, width, height, aspect, timeBase,
    clocks, field.clocks, field.frequency / ticks};
  clocks += field.clocks;
  return frame;
}

}
