#pragma once

#include <cstdio>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>
#include "video-frame.hpp"

namespace recording {

enum class Format { Ffv1, Mp4 };

// Resolve "Auto" and validate an explicit choice against this build.
auto selectFormat(std::string_view name) -> Format;
auto extension(Format format) -> const char*;

// Unset values let the platform choose encoder defaults.
struct Mp4Options {
  std::optional<unsigned> videoKbps, audioKbps, audioHz, keyframeFrames;
  enum class Profile { Auto, Baseline, Main, High } profile = Profile::Auto;
  std::optional<bool> frameReordering, fastStart;
  // Linux libx264 settings. CRF selects constant quality in place of a bitrate target.
  std::optional<unsigned> crf;
  std::string preset;
  // Windows Media Foundation quality-based VBR and encoding effort.
  std::optional<unsigned> quality, qualityVsSpeed;
};

struct MoviePart;

// One forward emulation interval. All calls are serialized by the frontend.
// Writes numbered parts synchronously; an exception leaves the current partial for recovery.
class Movie {
public:
  Movie(std::filesystem::path path, unsigned sampleRate, Format format, Mp4Options options = {});
  ~Movie();
  auto video(const VideoFrame& frame) -> void;
  auto audio(double left, double right) -> void;
  // Finish audio at endTick in the frame time base, padding only samples that never arrived.
  auto finish(std::optional<std::int64_t> endTick = {}) -> void;
  auto sampleRate() const -> unsigned { return rate; }
  // UTF-8 for the status message. While writing, this identifies the recoverable partial file.
  auto path() const -> std::string;

private:
  // A block is small enough to keep normal captures in memory and feed either muxer incrementally.
  static constexpr size_t AudioBlock = 8192;  // Stereo sample frames.
  auto pendingSamples() const -> int64_t;
  auto spillAudio() -> void;
  auto seekSpool(int64_t sample) -> void;
  auto writeAudio(int64_t frames) -> void;
  auto completeAudioBoundary(int64_t boundary) -> void;
  auto changesGeometry(const VideoFrame&) const -> bool;
  auto appendVideo(const VideoFrame&) -> void;
  auto openPart(const VideoFrame& frame) -> void;
  auto closePart() -> void;
  auto sampleBoundary(int64_t ticks) const -> int64_t;
  std::unique_ptr<MoviePart> part;
  std::filesystem::path base, output, partial, reservation;
  Format format;
  Mp4Options options;
  unsigned rate, number = 0;
  unsigned width = 0, height = 0;
  Rational timeBase{}, pixelAspect{};
  int64_t partClock = 0, samples = 0, partSample = 0;
  std::vector<int16_t> pending;
  // Excess pending PCM is kept in an automatically removed temporary file until video catches up.
  std::unique_ptr<std::FILE, decltype(&std::fclose)> spool{nullptr, std::fclose};
  int64_t spooled = 0, readSample = 0;
  // A split can wait one picture for mixer samples that arrive after the visual boundary.
  std::optional<VideoFrame> splitPicture;
  std::vector<std::uint8_t> splitPixels;
};

}
