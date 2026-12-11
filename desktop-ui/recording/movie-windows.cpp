#include "movie-part.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <codecapi.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <strmif.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <thread>

namespace recording {
namespace {

constexpr auto mediaUnavailable =
  "MP4 needs Windows Media Foundation with H.264 and AAC. On Windows N, install the Media Feature Pack.";

auto check(HRESULT status, const char* operation) -> void {
  if(SUCCEEDED(status)) return;
  char number[11]{};
  std::snprintf(number, sizeof(number), "0x%08lx", static_cast<unsigned long>(status));
  throw std::runtime_error(std::string(operation) + " (" + number + ")");
}

template<class T> struct ComPtr {
  T* value = nullptr;
  ComPtr() = default;
  ComPtr(const ComPtr&) = delete;
  auto operator=(const ComPtr&) -> ComPtr& = delete;
  ~ComPtr() { if(value) value->Release(); }
  auto operator->() const -> T* { return value; }
  auto put() -> T** { return &value; }
};

struct Dll {
  HMODULE module;
  explicit Dll(const wchar_t* name) : module(LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
    if(!module) throw std::runtime_error(mediaUnavailable);
  }
  ~Dll() { FreeLibrary(module); }

  template<class T> auto get(const char* name) const -> T {
    auto symbol = GetProcAddress(module, name);
    if(!symbol) throw std::runtime_error(mediaUnavailable);
    return reinterpret_cast<T>(symbol);
  }
};

// Delay the system DLL loads so an MP4-enabled executable still runs on Windows N.
struct Foundation {
  Dll platform{L"mfplat.dll"}, readwrite{L"mfreadwrite.dll"};
  decltype(&MFStartup) startup = platform.get<decltype(startup)>("MFStartup");
  decltype(&MFShutdown) shutdown = platform.get<decltype(shutdown)>("MFShutdown");
  decltype(&MFCreateAttributes) attributes = platform.get<decltype(attributes)>("MFCreateAttributes");
  decltype(&MFCreateMediaType) mediaType = platform.get<decltype(mediaType)>("MFCreateMediaType");
  decltype(&MFCreateSample) sample = platform.get<decltype(sample)>("MFCreateSample");
  decltype(&MFCreateMemoryBuffer) buffer = platform.get<decltype(buffer)>("MFCreateMemoryBuffer");
  decltype(&MFTEnumEx) encoderList = platform.get<decltype(encoderList)>("MFTEnumEx");
  decltype(&MFCreateSinkWriterFromURL) sinkWriter = readwrite.get<decltype(sinkWriter)>("MFCreateSinkWriterFromURL");
};

auto mf() -> Foundation& {
  static Foundation api;
  return api;
}

struct ComApartment {
  ComApartment() { check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "Initialize MP4 COM apartment"); }
  ~ComApartment() { CoUninitialize(); }
};

auto joinMta() -> void {
  // The guarded frontend can start or end the take on a different thread.
  thread_local ComApartment apartment;
}

struct MediaSession {
  MediaSession() {
    joinMta();
    check(mf().startup(MF_VERSION, MFSTARTUP_FULL), mediaUnavailable);
  }
  ~MediaSession() { mf().shutdown(); }
};

auto hasEncoder(REFGUID category, REFGUID major, REFGUID subtype) -> bool {
  MFT_REGISTER_TYPE_INFO output{major, subtype};
  IMFActivate** encoders = nullptr;
  UINT32 count = 0;
  auto status = mf().encoderList(category, MFT_ENUM_FLAG_SYNCMFT, nullptr, &output, &encoders, &count);
  for(UINT32 index = 0; index < count; ++index) encoders[index]->Release();
  CoTaskMemFree(encoders);
  return SUCCEEDED(status) && count > 0;
}

constexpr LONGLONG ticksPerSecond = 10'000'000; // Media Foundation timestamps are in 100 ns units.
constexpr unsigned aacBlockFrames = 1024;

auto timestamp(int64_t position, Rational unit) -> LONGLONG {
  // Convert each boundary from the part origin so rounding never accumulates across samples.
  return std::llround(static_cast<long double>(position) * unit.numerator * ticksPerSecond / unit.denominator);
}

auto pair(UINT32 high, UINT32 low) -> UINT64 {
  return (UINT64(high) << 32) | low;
}

auto initType(ComPtr<IMFMediaType>& type, REFGUID major, REFGUID subtype) -> void {
  check(mf().mediaType(type.put()), "Create MP4 media type");
  check(type->SetGUID(MF_MT_MAJOR_TYPE, major), "Set MP4 media type");
  check(type->SetGUID(MF_MT_SUBTYPE, subtype), "Set MP4 media subtype");
}

auto initSound(ComPtr<IMFMediaType>& type, REFGUID subtype, unsigned rate) -> void {
  initType(type, MFMediaType_Audio, subtype);
  check(type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2), "Set stereo MP4 audio");
  check(type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16), "Set MP4 audio bit depth");
  check(type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, rate), "Set MP4 audio rate");
}

auto setParameter(IMFAttributes* parameters, REFGUID key, unsigned value) -> void {
  check(parameters->SetUINT32(key, value), "Set Media Foundation encoding parameters");
}

auto setCodecValue(ICodecAPI* codec, REFGUID key, unsigned value, const char* name) -> void {
  VARIANT current{};
  auto result = codec->GetValue(&key, &current);
  bool matches = SUCCEEDED(result) && current.vt == VT_UI4 && current.ulVal == value;
  VariantClear(&current);
  if(matches) return;
  // Some Sink Writer versions apply the encoder's attribute store during negotiation.
  VARIANT setting{};
  setting.vt = VT_UI4;
  setting.ulVal = value;
  check(codec->SetValue(&key, &setting), name);
}

struct Sample {
  ComPtr<IMFSample> sample;
  ComPtr<IMFMediaBuffer> buffer;
  Sample(DWORD size, LONGLONG start, LONGLONG end) {
    check(mf().sample(sample.put()), "Make MP4 sample");
    check(mf().buffer(size, buffer.put()), "Allocate MP4 sample");
    check(buffer->SetCurrentLength(size), "Size MP4 sample");
    check(sample->AddBuffer(buffer.value), "Attach MP4 sample buffer");
    check(sample->SetSampleTime(start), "Set MP4 sample timestamp");
    check(sample->SetSampleDuration(end - start), "Set MP4 sample duration");
  }
};

struct LockedBuffer {
  IMFMediaBuffer* buffer;
  BYTE* data = nullptr;
  explicit LockedBuffer(IMFMediaBuffer* buffer) : buffer(buffer) {
    check(buffer->Lock(&data, nullptr, nullptr), "Lock MP4 sample");
  }
  ~LockedBuffer() { buffer->Unlock(); }
};

struct WindowsMp4Part final : MoviePart {
  MediaSession media; // Keep MF running until the sink and samples have been released.
  ComPtr<IMFSinkWriter> writer;
  DWORD pictureStream = 0, audioStream = 0;
  unsigned width = 0, height = 0, mixerRate = 0;
  unsigned scaleX = 1, scaleY = 1;
  unsigned minAudioFrames = 0;
  int64_t audioFrames = 0;

  auto initPicture(ComPtr<IMFMediaType>& type, REFGUID subtype, const VideoFrame& frame) -> void {
    initType(type, MFMediaType_Video, subtype);
    auto nominal = UINT32(std::llround(frame.nominalFrameRate * 1000));
    check(type->SetUINT64(MF_MT_FRAME_RATE, pair(nominal, 1000)), "Set nominal MP4 frame rate");
    check(type->SetUINT64(MF_MT_FRAME_SIZE, pair(width, height)), "Set MP4 geometry");
    check(type->SetUINT64(MF_MT_PIXEL_ASPECT_RATIO,
          pair(frame.pixelAspect.numerator * scaleY, frame.pixelAspect.denominator * scaleX)), "Set MP4 display aspect");
    check(type->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive), "Set progressive MP4 pictures");
    // The software encoder omits the matrix from its bitstream. Match the usual SD decoder default.
    check(type->SetUINT32(MF_MT_YUV_MATRIX, MFVideoTransferMatrix_BT601), "Set BT.601 matrix");
    check(type->SetUINT32(MF_MT_VIDEO_PRIMARIES, MFVideoPrimaries_SMPTE170M), "Set SMPTE 170M primaries");
    check(type->SetUINT32(MF_MT_TRANSFER_FUNCTION, MFVideoTransFunc_709), "Set BT.709 transfer");
    check(type->SetUINT32(MF_MT_VIDEO_NOMINAL_RANGE, MFNominalRange_16_235), "Set limited video range");
  }

  auto open(const std::filesystem::path& path, const VideoFrame& frame, unsigned rate, const Mp4Options& options) -> void {
    mixerRate = rate;
    scaleX += frame.width & 1;
    scaleY += frame.height & 1;
    width = frame.width * scaleX;
    height = frame.height * scaleY;

    ComPtr<IMFAttributes> sinkOptions;
    check(mf().attributes(sinkOptions.put(), 1), "Create MP4 sink options");
    check(sinkOptions->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE), "Use emulated rather than wall-clock pacing");
    check(mf().sinkWriter(path.c_str(), nullptr, sinkOptions.value, writer.put()), "Create Windows MP4 sink");

    ComPtr<IMFMediaType> h264;
    initPicture(h264, MFVideoFormat_H264, frame);
    check(h264->SetUINT32(MF_MT_AVG_BITRATE, options.videoKbps.value_or(4000) * 1000), "Set H.264 bitrate");
    using Profile = Mp4Options::Profile;
    if(options.profile != Profile::Auto) {
      UINT32 profile = eAVEncH264VProfile_Base;
      if(options.profile == Profile::Main) profile = eAVEncH264VProfile_Main;
      if(options.profile == Profile::High) profile = eAVEncH264VProfile_High;
      check(h264->SetUINT32(MF_MT_MPEG2_PROFILE, profile), "Set H.264 profile");
    }
    check(writer->AddStream(h264.value, &pictureStream), "Add H.264 stream");

    auto outputRate = options.audioHz.value_or(rate == 44100 ? 44100 : 48000);
    // Current Windows AAC encoders need input beyond two AAC blocks to emit short takes.
    minAudioFrames = (uint64_t(2 * aacBlockFrames + 1) * mixerRate + outputRate - 1) / outputRate;
    ComPtr<IMFMediaType> aac;
    initSound(aac, MFAudioFormat_AAC, outputRate);
    check(aac->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, options.audioKbps.value_or(96) * 125), "Set AAC bitrate");
    check(aac->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0), "Set raw AAC payload");
    check(writer->AddStream(aac.value, &audioStream), "Add AAC stream");

    ComPtr<IMFAttributes> parameters;
    check(mf().attributes(parameters.put(), 5), "Create H.264 encoding parameters");
    if(options.keyframeFrames) setParameter(parameters.value, CODECAPI_AVEncMPVGOPSize, *options.keyframeFrames);
    // The MP4 sink cannot express the initial display-time edit needed with B-frames.
    setParameter(parameters.value, CODECAPI_AVEncMPVDefaultBPictureCount, 0);
    if(options.qualityVsSpeed) setParameter(parameters.value, CODECAPI_AVEncCommonQualityVsSpeed, *options.qualityVsSpeed);
    if(options.quality) {
      setParameter(parameters.value, CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_Quality);
      setParameter(parameters.value, CODECAPI_AVEncCommonQuality, *options.quality);
    }
    ComPtr<IMFMediaType> nv12;
    initPicture(nv12, MFVideoFormat_NV12, frame);
    check(nv12->SetUINT32(MF_MT_DEFAULT_STRIDE, width), "Set NV12 pitch");
    check(writer->SetInputMediaType(pictureStream, nv12.value, parameters.value), "Configure Windows H.264 encoder");

    if(options.keyframeFrames || options.quality || options.qualityVsSpeed) {
      ComPtr<ICodecAPI> codec;
      check(writer->GetServiceForStream(pictureStream, GUID{}, IID_ICodecAPI,
                 reinterpret_cast<void**>(codec.put())), "Get Windows H.264 encoder settings");
      if(options.keyframeFrames) setCodecValue(codec.value, CODECAPI_AVEncMPVGOPSize, *options.keyframeFrames, "Set H.264 keyframe interval");
      if(options.qualityVsSpeed) setCodecValue(codec.value, CODECAPI_AVEncCommonQualityVsSpeed,
                                             *options.qualityVsSpeed, "Set H.264 encoding effort");
      if(options.quality) {
        setCodecValue(codec.value, CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_Quality, "Set H.264 quality mode");
        setCodecValue(codec.value, CODECAPI_AVEncCommonQuality, *options.quality, "Set H.264 quality");
      }
    }

    // Keep the mixer's clock for input PTS. The Sink Writer negotiates resampling to the AAC rate.
    ComPtr<IMFMediaType> pcm;
    initSound(pcm, MFAudioFormat_PCM, mixerRate);
    check(pcm->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4), "Set stereo PCM alignment");
    check(pcm->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, mixerRate * 4), "Set stereo PCM byte rate");
    check(writer->SetInputMediaType(audioStream, pcm.value, nullptr), "Configure Windows AAC encoder");
    check(writer->BeginWriting(), "Start Windows MP4");
  }

  auto waitForSpace(DWORD stream) -> void {
    // With wall-clock throttling disabled, cap pending input if emulation outruns the encoders.
    auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    for(;;) {
      MF_SINK_WRITER_STATISTICS statistics{};
      statistics.cb = sizeof(statistics);
      check(writer->GetStatistics(stream, &statistics), "Read MP4 encoder queue");
      if(statistics.dwByteCountQueued < 64u * 1024 * 1024) return;
      if(std::chrono::steady_clock::now() >= deadline) throw std::runtime_error("Timed out waiting for Windows MP4 encoder");
      std::this_thread::sleep_for(std::chrono::milliseconds(1));
    }
  }

  auto writeVideo(const VideoFrame& frame) -> void override {
    joinMta();
    waitForSpace(pictureStream);
    auto start = timestamp(frame.pts, frame.timeBase);
    auto end = timestamp(frame.pts + frame.duration, frame.timeBase);
    Sample picture(width * height * 3 / 2, start, end);
    {
      LockedBuffer dst(picture.buffer.value);
      auto chroma = dst.data + size_t(width) * height;
      // Average chroma over each 2x2 block. Odd axes repeat source pixels and are compensated in the SAR.
      for(unsigned y = 0; y < height; y += 2) {
        for(unsigned x = 0; x < width; x += 2) {
          int r = 0, g = 0, b = 0;
          for(unsigned dy = 0; dy < 2; ++dy) {
            auto row = frame.pixels + size_t((y + dy) / scaleY) * frame.pitch;
            auto luma = dst.data + size_t(y + dy) * width + x;
            for(unsigned dx = 0; dx < 2; ++dx) {
              auto px = row + 4 * ((x + dx) / scaleX);
              luma[dx] = 16 + ((66 * px[2] + 129 * px[1] + 25 * px[0] + 128) >> 8);
              r += px[2];
              g += px[1];
              b += px[0];
            }
          }
          auto uv = chroma + size_t(y / 2) * width + x;
          uv[0] = 128 + ((-38 * r - 74 * g + 112 * b + 512) >> 10);
          uv[1] = 128 + ((112 * r - 94 * g - 18 * b + 512) >> 10);
        }
      }
    }
    check(writer->WriteSample(pictureStream, picture.sample.value), "Encode Windows H.264 picture");
  }

  auto writeAudio(std::span<const int16_t> stereo, int64_t firstSample) -> void override {
    joinMta();
    waitForSpace(audioStream);
    Rational unit{1, int(mixerRate)};
    auto end = firstSample + int64_t(stereo.size() / 2);
    Sample sound(DWORD(stereo.size_bytes()), timestamp(firstSample, unit), timestamp(end, unit));
    {
      LockedBuffer dst(sound.buffer.value);
      std::memcpy(dst.data, stereo.data(), stereo.size_bytes());
    }
    check(writer->WriteSample(audioStream, sound.sample.value), "Encode Windows AAC audio");
    audioFrames = end;
  }

  auto finish() -> void override {
    joinMta();
    // AAC drain alone produces no packet if a short part never fills one encoder block.
    if(audioFrames && audioFrames < minAudioFrames) {
      std::vector<int16_t> silence(size_t(minAudioFrames - audioFrames) * 2);
      writeAudio(silence, audioFrames);
    }
    check(writer->Finalize(), "Finalize Windows MP4");
  }
};

}

auto requireMediaFoundationMp4() -> void {
  MediaSession media;
  if(!hasEncoder(MFT_CATEGORY_VIDEO_ENCODER, MFMediaType_Video, MFVideoFormat_H264)
  || !hasEncoder(MFT_CATEGORY_AUDIO_ENCODER, MFMediaType_Audio, MFAudioFormat_AAC)) {
    throw std::runtime_error(mediaUnavailable);
  }
}

auto openMp4Part(const std::filesystem::path& path, const VideoFrame& frame, unsigned rate, const Mp4Options& options)
-> std::unique_ptr<MoviePart> {
  auto part = std::make_unique<WindowsMp4Part>();
  part->open(path, frame, rate, options);
  return part;
}

}
