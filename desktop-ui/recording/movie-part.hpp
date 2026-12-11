#pragma once

#include "movie.hpp"
#include <span>

namespace recording {

// One open container. Timestamps are relative to this part and buffers are valid for the call.
struct MoviePart {
  virtual ~MoviePart() = default;
  virtual auto writeVideo(const VideoFrame& frame) -> void = 0;
  virtual auto writeAudio(std::span<const int16_t> stereo, int64_t firstSample) -> void = 0;
  virtual auto finish() -> void = 0;
};

auto openFfv1Part(const std::filesystem::path&, const VideoFrame&, unsigned rate) -> std::unique_ptr<MoviePart>;
auto ffv1Available() -> bool;
auto openMp4Part(const std::filesystem::path&, const VideoFrame&, unsigned rate, const Mp4Options&) -> std::unique_ptr<MoviePart>;
// Check linked FFmpeg capabilities before taking a filename or attaching to the emulator.
auto requireFfmpegMp4() -> void;
auto requireMediaFoundationMp4() -> void;

}
