#include "movie-part.hpp"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace recording {
namespace fs = std::filesystem;

auto selectFormat(std::string_view name) -> Format {
  if(name.empty() || name == "Auto") {
    #if defined(ARES_ENABLE_FFV1)
    if(ffv1Available()) return Format::Ffv1;
    #endif
    #if defined(ARES_ENABLE_MP4)
    name = "mp4";
    #else
    name = "ffv1";
    #endif
  }
  #if defined(ARES_ENABLE_FFV1)
  if(name == "ffv1" || name == "FFV1") {
    if(!ffv1Available()) throw std::runtime_error("FFV1 recording needs FFmpeg with the FFV1 encoder, Matroska muxer and file output.");
    return Format::Ffv1;
  }
  #endif
  #if defined(ARES_ENABLE_MP4)
  if(name == "mp4" || name == "MP4") {
    #if defined(ARES_MP4_FFMPEG)
    requireFfmpegMp4();
    #endif
    #if defined(ARES_MP4_MEDIA_FOUNDATION)
    requireMediaFoundationMp4();
    #endif
    return Format::Mp4;
  }
  #endif
  throw std::runtime_error("Recording format '" + std::string(name) + "' is unavailable. Choose Auto or an available format.");
}

auto extension(Format format) -> const char* {
  return format == Format::Ffv1 ? ".mkv" : ".mp4";
}

static auto sameRatio(Rational a, Rational b) -> bool {
  return int64_t(a.numerator) * b.denominator == int64_t(b.numerator) * a.denominator;
}

Movie::Movie(fs::path path, unsigned sampleRate, Format format, Mp4Options options)
: base(std::move(path)), format(format), options(std::move(options)), rate(sampleRate) {
  if(!rate) throw std::runtime_error("Audio mixer has no sample rate");
  pending.reserve(AudioBlock * 2);
}

Movie::~Movie() = default;

auto Movie::path() const -> std::string {
  auto utf8 = (partial.empty() ? output : partial).u8string();
  return {utf8.begin(), utf8.end()};
}

auto Movie::audio(double left, double right) -> void {
  if(pending.size() == AudioBlock * 2) spillAudio();
  for(auto value : {left, right}) pending.push_back(int16_t(std::clamp(value, -1.0, 1.0) * 32767.0));
}

auto Movie::pendingSamples() const -> int64_t {
  return spooled - readSample + int64_t(pending.size() / 2);
}

auto Movie::seekSpool(int64_t sample) -> void {
  // Seeking synchronizes the stdio buffer before switching between writes and reads.
  #ifdef _WIN32
  auto result = _fseeki64(spool.get(), sample * 4, SEEK_SET);
  #else
  auto result = fseeko(spool.get(), sample * 4, SEEK_SET);
  #endif
  if(result != 0) throw std::system_error(errno, std::generic_category(), "Seek temporary recording audio");
}

auto Movie::spillAudio() -> void {
  if(!spool) {
    #ifdef _WIN32
    // The Windows CRT's tmpfile may require write access to the drive root.
    // Reserve a sibling in the recording directory and unlink it on close.
    for(unsigned attempt = 1; ; ++attempt) {
      auto path = base;
      path += L".audio-" + std::to_wstring(attempt) + L".partial";
      auto handle = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
        CREATE_NEW, FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
      if(handle == INVALID_HANDLE_VALUE) {
        auto error = GetLastError();
        if(error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS) continue;
        throw std::system_error(error, std::system_category(), "Open temporary recording audio");
      }
      auto fd = _open_osfhandle(reinterpret_cast<intptr_t>(handle), _O_BINARY | _O_RDWR);
      if(fd < 0) {
        auto error = errno;
        CloseHandle(handle);
        throw std::system_error(error, std::generic_category(), "Open temporary recording audio");
      }
      spool.reset(_fdopen(fd, "w+b"));
      if(!spool) {
        auto error = errno;
        _close(fd);
        throw std::system_error(error, std::generic_category(), "Open temporary recording audio");
      }
      break;
    }
    #else
    spool.reset(std::tmpfile());
    if(!spool) throw std::system_error(errno, std::generic_category(), "Open temporary recording audio");
    #endif
  }
  seekSpool(spooled);
  if(std::fwrite(pending.data(), sizeof(int16_t), pending.size(), spool.get()) != pending.size()) {
    throw std::system_error(errno, std::generic_category(), "Write temporary recording audio");
  }
  spooled += pending.size() / 2;
  pending.clear();
}

auto Movie::sampleBoundary(int64_t ticks) const -> int64_t {
  // Round from the common take origin, so cuts never sum rounded frame lengths.
  return std::llround(static_cast<long double>(ticks) * timeBase.numerator * rate / timeBase.denominator);
}

auto Movie::writeAudio(int64_t frames) -> void {
  if(frames && readSample < spooled) {
    std::array<int16_t, AudioBlock * 2> block;
    seekSpool(readSample);
    while(frames && readSample < spooled) {
      auto count = std::min({frames, spooled - readSample, int64_t(AudioBlock)});
      if(std::fread(block.data(), sizeof(int16_t), count * 2, spool.get()) != size_t(count) * 2) {
        throw std::runtime_error("Read temporary recording audio");
      }
      part->writeAudio({block.data(), size_t(count) * 2}, samples - partSample);
      readSample += count;
      samples += count;
      frames -= count;
    }
    if(readSample == spooled) {
      spool.reset();
      spooled = readSample = 0;
    }
  }
  if(!frames) return;
  part->writeAudio({pending.data(), size_t(frames) * 2}, samples - partSample);
  pending.erase(pending.begin(), pending.begin() + frames * 2);
  samples += frames;
}

auto Movie::openPart(const VideoFrame& frame) -> void {
  for(;;) {
    output = base;
    if(++number > 1) {
      auto name = base.stem();
      name += "-" + std::to_string(number) + extension(format);
      output.replace_filename(name);
    }
    // A dangling symlink occupies the name just as a complete movie does.
    if(fs::symlink_status(output).type() != fs::file_type::not_found) continue;
    reservation = output;
    reservation += ".partial";
    partial = reservation;
    // AVAssetWriter needs a nonexistent output file. Reserve its parent directory instead.
    if(format == Format::Mp4) {
      std::error_code error;
      if(!fs::create_directory(reservation, error)) {
        if(!error || error == std::errc::file_exists) continue;
        throw std::system_error(error, "Reserve movie directory");
      }
      partial /= "recording.mp4";
    } else {
#ifdef _WIN32
      // Windows CRTs differ on exclusive fopen modes. CREATE_NEW reserves the path atomically.
      auto file = CreateFileW(partial.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
      if(file == INVALID_HANDLE_VALUE) {
        auto error = GetLastError();
        if(error == ERROR_FILE_EXISTS || error == ERROR_ALREADY_EXISTS) continue;
        throw std::system_error(error, std::system_category(), "Reserve movie file");
      }
      CloseHandle(file);
#else
      auto fp = std::fopen(partial.c_str(), "wbx");
      if(!fp && errno == EEXIST) continue;
      if(!fp) throw std::system_error(errno, std::generic_category(), "Reserve movie file");
      std::fclose(fp);
#endif
    }
    if(fs::symlink_status(output).type() == fs::file_type::not_found) break;
    fs::remove(reservation);
  }

  partClock = frame.pts;
  partSample = samples;
  timeBase = frame.timeBase;
  pixelAspect = frame.pixelAspect;
  width = frame.width;
  height = frame.height;
  #if defined(ARES_ENABLE_FFV1)
  if(format == Format::Ffv1) part = openFfv1Part(partial, frame, rate);
  #endif
  #if defined(ARES_ENABLE_MP4)
  if(format == Format::Mp4) part = openMp4Part(partial, frame, rate, options);
  #endif
  if(!part) throw std::runtime_error("Recording format is unavailable");
}

auto Movie::changesGeometry(const VideoFrame& frame) const -> bool {
  return frame.width != width || frame.height != height || !sameRatio(pixelAspect, frame.pixelAspect);
}

auto Movie::appendVideo(const VideoFrame& frame) -> void {
  if(part) {
    // Flush audio up to the new picture's start before opening a part at that boundary.
    writeAudio(std::clamp<int64_t>(sampleBoundary(frame.pts) - samples, 0, pendingSamples()));
    if(changesGeometry(frame)) closePart();
  }
  if(!part) openPart(frame);
  auto local = frame;
  local.pts -= partClock;
  part->writeVideo(local);
}

auto Movie::video(const VideoFrame& frame) -> void {
  if(part && !sameRatio(timeBase, frame.timeBase)) throw std::runtime_error("Recording frame time base changed");
  if(splitPicture) {
    if(samples + pendingSamples() < sampleBoundary(splitPicture->pts)) {
      throw std::runtime_error("Audio mixer did not reach the recording split boundary");
    }
    appendVideo(*splitPicture);
    splitPicture.reset();
  }
  if(part && changesGeometry(frame) && samples + pendingSamples() < sampleBoundary(frame.pts)) {
    // Keep the previous part open for late PCM. Only the first picture of the
    // new geometry needs to outlive its callback.
    auto pitch = size_t(frame.width) * 4;
    splitPixels.resize(pitch * frame.height);
    for(unsigned y = 0; y < frame.height; ++y) {
      std::copy_n(frame.pixels + y * size_t(frame.pitch), pitch, splitPixels.data() + y * pitch);
    }
    splitPicture = frame;
    splitPicture->pixels = splitPixels.data();
    splitPicture->pitch = pitch;
    return;
  }
  appendVideo(frame);
}

auto Movie::completeAudioBoundary(int64_t boundary) -> void {
  writeAudio(std::clamp<int64_t>(boundary - samples, 0, pendingSamples()));
  // Once stopped, no further mixer samples can arrive. Pad an incomplete cut
  // so the retained picture still starts at the intended audio sample index.
  std::array<int16_t, AudioBlock * 2> silence{};
  while(samples < boundary) {
    auto count = std::min<int64_t>(boundary - samples, AudioBlock);
    part->writeAudio({silence.data(), size_t(count) * 2}, samples - partSample);
    samples += count;
  }
}

auto Movie::closePart() -> void {
  part->finish();
  // Release AVAssetWriter's Fast Start working files before publishing and removing the reservation.
  part.reset();
#if defined(__APPLE__)
  if(renamex_np(partial.c_str(), output.c_str(), RENAME_EXCL) < 0)
    throw std::system_error(errno, std::generic_category(), "Publish recording");
#elif defined(_WIN32)
  if(!MoveFileW(partial.c_str(), output.c_str()))
    throw std::system_error(GetLastError(), std::system_category(), "Publish recording");
#else
  // A hard link publishes the completed file atomically and fails if its name is already taken.
  fs::create_hard_link(partial, output);
  fs::remove(partial);
#endif
  if(format == Format::Mp4) {
    // Publication already succeeded. Leave an unexpected directory entry for recovery.
    std::error_code ignored;
    fs::remove(reservation, ignored);
  }
  partial.clear();
}

auto Movie::finish(std::optional<std::int64_t> endTick) -> void {
  if(!part) return;
  if(splitPicture) {
    completeAudioBoundary(sampleBoundary(splitPicture->pts));
    appendVideo(*splitPicture);
    splitPicture.reset();
  }
  if(endTick) completeAudioBoundary(sampleBoundary(*endTick));
  else writeAudio(pendingSamples());
  closePart();
}

}
