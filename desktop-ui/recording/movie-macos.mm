#include "movie-part.hpp"

#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>
#import <CoreMedia/CoreMedia.h>

#include <chrono>
#include <cstring>
#include <deque>
#include <stdexcept>
#include <thread>
#include <utility>

namespace recording {
namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

// Own retained Core Foundation objects along every sample creation path.
template<typename T> struct Ref {
  Ref() = default;
  Ref(const Ref&) = delete;
  Ref(Ref&& other) noexcept : value(std::exchange(other.value, nullptr)) {}
  auto operator=(const Ref&) -> Ref& = delete;
  T value = nullptr;
  ~Ref() { if(value) CFRelease(value); }
};

auto check(OSStatus status, const char* operation) -> void {
  if(status) throw std::runtime_error(std::string(operation) + " (" + std::to_string(status) + ")");
}

auto timestamp(int64_t ticks, Rational base) -> CMTime {
  return CMTimeMake(ticks * base.numerator, base.denominator);
}

auto videoSettings(const VideoFrame& frame, const Mp4Options& options) -> NSDictionary* {
  NSMutableDictionary* compression = [@{AVVideoExpectedSourceFrameRateKey: @(frame.nominalFrameRate)} mutableCopy];
  if(options.videoKbps) compression[AVVideoAverageBitRateKey] = @(*options.videoKbps * 1000);
  if(options.keyframeFrames) compression[AVVideoMaxKeyFrameIntervalKey] = @(*options.keyframeFrames);
  // AVAssetWriter can shorten the last presentation interval when reordering
  // variable-duration pictures. Keep the emulated intervals intact in Auto.
  compression[AVVideoAllowFrameReorderingKey] = @(options.frameReordering.value_or(false));
  using Profile = Mp4Options::Profile;
  switch(options.profile) {
  case Profile::Auto: break;
  case Profile::Baseline: compression[AVVideoProfileLevelKey] = AVVideoProfileLevelH264BaselineAutoLevel; break;
  case Profile::Main: compression[AVVideoProfileLevelKey] = AVVideoProfileLevelH264MainAutoLevel; break;
  case Profile::High: compression[AVVideoProfileLevelKey] = AVVideoProfileLevelH264HighAutoLevel; break;
  }
  // The encoder rounds fractional clean-aperture offsets. Duplicate the odd
  // axis instead so every row or column survives, then compensate in the SAR.
  auto widthScale = 1 + (frame.width & 1);
  auto heightScale = 1 + (frame.height & 1);
  return @{
    AVVideoCodecKey: AVVideoCodecTypeH264,
    AVVideoWidthKey: @(frame.width * widthScale), AVVideoHeightKey: @(frame.height * heightScale),
    AVVideoCompressionPropertiesKey: compression,
    AVVideoPixelAspectRatioKey: @{
      AVVideoPixelAspectRatioHorizontalSpacingKey: @(frame.pixelAspect.numerator * heightScale),
      AVVideoPixelAspectRatioVerticalSpacingKey: @(frame.pixelAspect.denominator * widthScale)
    },
    AVVideoColorPropertiesKey: @{
      AVVideoColorPrimariesKey: AVVideoColorPrimaries_ITU_R_709_2,
      AVVideoTransferFunctionKey: AVVideoTransferFunction_ITU_R_709_2,
      AVVideoYCbCrMatrixKey: AVVideoYCbCrMatrix_ITU_R_709_2
    }
  };
}

struct Mp4Part final : MoviePart {
  // AVAssetWriter can block one input until the other moves forward. Only the
  // movie writer pumps these queues, and each queued buffer owns its data.
  struct Track {
    AVAssetWriterInput* input = nil;
    std::deque<Ref<CMSampleBufferRef>> pending;
    bool finished = false;
  };

  AVAssetWriter* writer = nil;
  Track video, audio;
  Ref<CVPixelBufferPoolRef> pool;
  Ref<CMAudioFormatDescriptionRef> pcm;
  CMTime end = kCMTimeZero;
  unsigned rate = 0;

  ~Mp4Part() override {
    @autoreleasepool {
      if(writer.status == AVAssetWriterStatusWriting) [writer cancelWriting];
    }
  }

  auto fail(const char* operation, NSError* error = nil) -> void {
    NSError* failure = error ? error : writer.error;
    NSString* description = failure.localizedDescription;
    auto detail = description.UTF8String;
    throw std::runtime_error(std::string(operation) + (detail ? std::string(": ") + detail : ""));
  }

  auto open(const std::filesystem::path& path, const VideoFrame& frame, unsigned mixerRate, const Mp4Options& options) -> void {
    @autoreleasepool {
      rate = mixerRate;
      auto url = [NSURL fileURLWithFileSystemRepresentation:path.c_str() isDirectory:NO relativeToURL:nil];
      NSError* error = nil;
      writer = [[AVAssetWriter alloc] initWithURL:url fileType:AVFileTypeMPEG4 error:&error];
      if(!writer) fail("Open MP4", error);
      if(options.fastStart) writer.shouldOptimizeForNetworkUse = *options.fastStart;

      auto output = videoSettings(frame, options);
      if(![writer canApplyOutputSettings:output forMediaType:AVMediaTypeVideo]) {
        throw std::runtime_error("H.264 rejected the MP4 video settings. Choose Auto or a supported value.");
      }
      video.input = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeVideo outputSettings:output];
      // Use an exact timescale for VI/video clocks to avoid rounding to the default 600 Hz.
      video.input.mediaTimeScale = frame.timeBase.denominator;

      const AudioStreamBasicDescription format{
        double(rate), kAudioFormatLinearPCM, kAudioFormatFlagIsSignedInteger | kAudioFormatFlagIsPacked,
        4, 1, 4, 2, 16, 0
      };
      AudioChannelLayout stereo{};
      stereo.mChannelLayoutTag = kAudioChannelLayoutTag_Stereo;
      check(CMAudioFormatDescriptionCreate(kCFAllocatorDefault, &format, sizeof(stereo), &stereo,
                            0, nullptr, nullptr, &pcm.value), "Describe stereo PCM input");

      auto outputRate = options.audioHz.value_or(rate == 44100 ? 44100 : 48000);
      NSMutableDictionary* audioOutput = [@{
        AVFormatIDKey: @(kAudioFormatMPEG4AAC), AVSampleRateKey: @(outputRate), AVNumberOfChannelsKey: @2
      } mutableCopy];
      if(options.audioKbps) audioOutput[AVEncoderBitRateKey] = @(*options.audioKbps * 1000);
      if(![writer canApplyOutputSettings:audioOutput forMediaType:AVMediaTypeAudio]) {
        throw std::runtime_error("AAC rejected the MP4 audio settings. Choose Auto or a supported value.");
      }
      audio.input = [AVAssetWriterInput assetWriterInputWithMediaType:AVMediaTypeAudio
                                       outputSettings:audioOutput sourceFormatHint:pcm.value];

      if(![writer canAddInput:video.input] || ![writer canAddInput:audio.input]) fail("Add MP4 streams");
      // The source supplies interleaved live samples. Offline mode can wait
      // for more of one stream than the bounded queues can keep in flight.
      video.input.expectsMediaDataInRealTime = YES;
      audio.input.expectsMediaDataInRealTime = YES;
      [writer addInput:video.input];
      [writer addInput:audio.input];
      if(![writer startWriting]) fail("Start MP4 writer. Check the MP4 settings");
      [writer startSessionAtSourceTime:kCMTimeZero];

      auto attributes = @{
        (__bridge id)kCVPixelBufferPixelFormatTypeKey: @(kCVPixelFormatType_32BGRA),
        (__bridge id)kCVPixelBufferWidthKey: output[AVVideoWidthKey],
        (__bridge id)kCVPixelBufferHeightKey: output[AVVideoHeightKey],
        (__bridge id)kCVPixelBufferIOSurfacePropertiesKey: @{}
      };
      check(CVPixelBufferPoolCreate(kCFAllocatorDefault, nullptr, (__bridge CFDictionaryRef)attributes, &pool.value),
            "Create MP4 pixel buffer pool");
    }
  }

  auto append(Track& track, const char* operation) -> bool {
    if(track.pending.empty() || !track.input.readyForMoreMediaData) return false;
    if(![track.input appendSampleBuffer:track.pending.front().value]) fail(operation);
    track.pending.pop_front();
    return true;
  }

  auto pump() -> void {
    if(writer.status != AVAssetWriterStatusWriting) fail("Write MP4");
    for(;;) {
      bool picture = append(video, "Encode H.264. Check the MP4 video settings");
      bool sound = append(audio, "Encode AAC. Check the MP4 audio settings");
      if(!picture && !sound) return;
    }
  }

  auto queue(Track& track, Ref<CMSampleBufferRef>&& sample) -> void {
    track.pending.push_back(std::move(sample));
    pump();
    // Apply backpressure at a fixed frame count, so even a stalled encoder has bounded memory.
    auto deadline = Clock::now() + 10s;
    while(track.pending.size() >= 8) {
      if(Clock::now() >= deadline) fail("Timed out waiting for MP4 encoder");
      std::this_thread::sleep_for(1ms);
      pump();
    }
  }

  auto writeVideo(const VideoFrame& frame) -> void override {
    @autoreleasepool {
      Ref<CVPixelBufferRef> buffer;
      check(CVPixelBufferPoolCreatePixelBuffer(kCFAllocatorDefault, pool.value, &buffer.value), "Allocate MP4 picture");
      check(CVPixelBufferLockBaseAddress(buffer.value, 0), "Lock MP4 picture");
      auto pixels = static_cast<uint8_t*>(CVPixelBufferGetBaseAddress(buffer.value));
      auto stride = CVPixelBufferGetBytesPerRow(buffer.value);
      auto width = CVPixelBufferGetWidth(buffer.value);
      auto height = CVPixelBufferGetHeight(buffer.value);
      auto widthScale = width / frame.width;
      auto heightScale = height / frame.height;
      for(unsigned y = 0; y < height; ++y) {
        auto row = frame.pixels + y / heightScale * size_t(frame.pitch);
        auto dst = pixels + y * stride;
        if(widthScale == 1) {
          std::memcpy(dst, row, width * 4);
        } else {
          for(unsigned x = 0; x < frame.width; ++x) {
            std::memcpy(dst + x * 8, row + x * 4, 4);
            std::memcpy(dst + x * 8 + 4, row + x * 4, 4);
          }
        }
        for(unsigned x = 0; x < width; ++x) dst[x * 4 + 3] = 255;
      }
      check(CVPixelBufferUnlockBaseAddress(buffer.value, 0), "Unlock MP4 picture");

      Ref<CMVideoFormatDescriptionRef> description;
      check(CMVideoFormatDescriptionCreateForImageBuffer(kCFAllocatorDefault, buffer.value, &description.value),
            "Describe MP4 picture");
      const CMSampleTimingInfo timing{timestamp(frame.duration, frame.timeBase), timestamp(frame.pts, frame.timeBase),
                                    kCMTimeInvalid};
      Ref<CMSampleBufferRef> sample;
      check(CMSampleBufferCreateReadyWithImageBuffer(kCFAllocatorDefault, buffer.value, description.value, &timing, &sample.value),
            "Time MP4 picture");
      queue(video, std::move(sample));
      end = CMTimeMaximum(end, CMTimeAdd(timing.presentationTimeStamp, timing.duration));
    }
  }

  auto writeAudio(std::span<const int16_t> stereo, int64_t firstSample) -> void override {
    @autoreleasepool {
      Ref<CMBlockBufferRef> data;
      check(CMBlockBufferCreateWithMemoryBlock(kCFAllocatorDefault, nullptr, stereo.size_bytes(), kCFAllocatorDefault,
                                  nullptr, 0, stereo.size_bytes(), kCMBlockBufferAssureMemoryNowFlag, &data.value),
            "Allocate MP4 audio");
      check(CMBlockBufferReplaceDataBytes(stereo.data(), data.value, 0, stereo.size_bytes()), "Copy MP4 audio");
      auto frames = stereo.size() / 2;
      const CMSampleTimingInfo timing{CMTimeMake(1, rate), CMTimeMake(firstSample, rate), kCMTimeInvalid};
      const size_t stride = 4;
      Ref<CMSampleBufferRef> sample;
      check(CMSampleBufferCreateReady(kCFAllocatorDefault, data.value, pcm.value, frames, 1, &timing, 1, &stride, &sample.value),
            "Time MP4 audio");
      queue(audio, std::move(sample));
      end = CMTimeMaximum(end, CMTimeMake(firstSample + frames, rate));
    }
  }

  auto finish() -> void override {
    @autoreleasepool {
      if(writer.status != AVAssetWriterStatusWriting) fail("Finalize MP4");
      auto deadline = Clock::now() + 10s;
      for(;;) {
        pump();
        if(video.pending.empty() && audio.pending.empty()) break;
        // Give the muxer permission to drain the other track when one has ended.
        for(auto track : {&video, &audio}) {
          if(track->pending.empty() && !track->finished) {
            [track->input markAsFinished];
            track->finished = true;
          }
        }
        if(Clock::now() >= deadline) fail("Timed out draining MP4 samples");
        std::this_thread::sleep_for(1ms);
      }
      // Declare the last picture's end explicitly, then drain delayed H.264 and AAC packets.
      [writer endSessionAtSourceTime:end];
      if(!video.finished) [video.input markAsFinished];
      if(!audio.finished) [audio.input markAsFinished];
      auto done = dispatch_semaphore_create(0);
      [writer finishWritingWithCompletionHandler:^{ dispatch_semaphore_signal(done); }];
      if(dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 30 * NSEC_PER_SEC))) fail("Timed out finalizing MP4");
      if(writer.status != AVAssetWriterStatusCompleted) fail("Finalize MP4");
    }
  }
};

}

auto openMp4Part(const std::filesystem::path& path, const VideoFrame& frame, unsigned rate, const Mp4Options& options)
-> std::unique_ptr<MoviePart> {
  auto part = std::make_unique<Mp4Part>();
  @try {
    part->open(path, frame, rate, options);
  } @catch(NSException* error) {
    throw std::runtime_error(std::string("Open MP4. Check the encoder settings: ") + error.reason.UTF8String);
  }
  return part;
}

}
