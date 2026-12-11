#pragma once

#include "video-frame.hpp"
#include <sfc/ppu/native-video.hpp>
#include <vector>

namespace recording {

// Expands native PPU dots and retains the previous interlace field for a single take.
class SnesVideo {
public:
  // The returned pixels remain valid until the next call or the end of the take.
  auto convert(const ares::SuperFamicom::NativeVideoFrame& field) -> VideoFrame;

private:
  std::vector<std::uint8_t> pixels;
  unsigned width = 0, height = 0;
  std::int64_t clocks = 0;
};

}
