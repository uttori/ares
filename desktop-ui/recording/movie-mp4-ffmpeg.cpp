#include "movie-part.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <stdexcept>

extern "C" {
#include <libavcodec/avcodec.h>
#include <libavformat/avformat.h>
#include <libavutil/audio_fifo.h>
#include <libavutil/opt.h>
#include <libswresample/swresample.h>
#include <libswscale/swscale.h>
}

namespace recording {
namespace {

auto check(int result, const char* operation) -> void {
  if(result >= 0) return;
  char message[AV_ERROR_MAX_STRING_SIZE]{};
  av_strerror(result, message, sizeof(message));
  throw std::runtime_error(std::string(operation) + ": " + message);
}

struct Track {
  AVCodecContext* encoder = nullptr;
  AVStream* stream = nullptr;  // Owned by the muxer.
  AVFrame* frame = nullptr;

  ~Track() {
    av_frame_free(&frame);
    avcodec_free_context(&encoder);
  }

  auto allocate(AVFormatContext* muxer, const char* codec) -> void {
    encoder = avcodec_alloc_context3(avcodec_find_encoder_by_name(codec));
    stream = avformat_new_stream(muxer, nullptr);
    frame = av_frame_alloc();
    if(!encoder || !stream || !frame) throw std::bad_alloc();
    if(muxer->oformat->flags & AVFMT_GLOBALHEADER) encoder->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
  }

  auto open(const char* operation) -> void {
    check(avcodec_open2(encoder, encoder->codec, nullptr), operation);
    stream->time_base = encoder->time_base;
    check(avcodec_parameters_from_context(stream->codecpar, encoder), operation);
  }
};

struct FfmpegMp4Part final : MoviePart {
  AVFormatContext* muxer = nullptr;
  AVPacket* packet = nullptr;
  Track video, audio;
  SwsContext* scale = nullptr;
  SwrContext* resample = nullptr;
  AVAudioFifo* audioFifo = nullptr;

  unsigned widthScale = 1, heightScale = 1;
  std::vector<uint8_t> rgb;  // Includes the end-of-plane padding required by swscale.
  std::array<std::vector<float>, 2> converted;
  std::map<int64_t, int64_t> pictureDurations;  // Only pictures buffered by libx264.
  int64_t mixerSamples = 0;   // Stereo frames received at the desktop mixer rate.
  int64_t encodedSamples = 0; // Stereo frames sent at the AAC output rate.

  ~FfmpegMp4Part() override {
    sws_freeContext(scale);
    swr_free(&resample);
    av_audio_fifo_free(audioFifo);
    av_packet_free(&packet);
    if(muxer && muxer->pb) avio_closep(&muxer->pb);
    avformat_free_context(muxer);
  }

  auto openVideo(const VideoFrame& source, const Mp4Options& options) -> void {
    video.allocate(muxer, "libx264");
    widthScale += source.width & 1;
    heightScale += source.height & 1;

    auto encoder = video.encoder;
    encoder->width = source.width * widthScale;
    encoder->height = source.height * heightScale;
    encoder->pix_fmt = AV_PIX_FMT_YUV420P;
    encoder->sample_aspect_ratio = {source.pixelAspect.numerator * int(heightScale),
                                  source.pixelAspect.denominator * int(widthScale)};
    encoder->time_base = {source.timeBase.numerator, source.timeBase.denominator};
    encoder->framerate = av_d2q(source.nominalFrameRate, 1'000'000);
    encoder->color_range = AVCOL_RANGE_MPEG;
    encoder->colorspace = AVCOL_SPC_BT709;
    encoder->color_primaries = AVCOL_PRI_BT709;
    encoder->color_trc = AVCOL_TRC_BT709;
    using Profile = Mp4Options::Profile;
    const char* profile = nullptr;
    switch(options.profile) {
    case Profile::Auto: break;
    case Profile::Baseline: profile = "baseline"; break;
    case Profile::Main: profile = "main"; break;
    case Profile::High: profile = "high"; break;
    }
    encoder->max_b_frames = options.frameReordering.value_or(true) && options.profile != Profile::Baseline ? 2 : 0;
    if(options.keyframeFrames) encoder->gop_size = *options.keyframeFrames;
    if(profile) check(av_opt_set(encoder->priv_data, "profile", profile, 0), "Set H.264 profile");
    // Fast presets can disable these tools. Keep the requested profile in the actual bitstream.
    if(options.profile == Profile::Main) check(av_opt_set_int(encoder->priv_data, "coder", 1, 0), "Use H.264 CABAC");
    if(options.profile == Profile::High) check(av_opt_set_int(encoder->priv_data, "8x8dct", 1, 0), "Use H.264 8×8 transform");
    auto preset = options.preset.empty() ? "veryfast" : options.preset.c_str();
    check(av_opt_set(encoder->priv_data, "preset", preset, 0), "Set H.264 speed preset");
    if(options.videoKbps) encoder->bit_rate = int64_t(*options.videoKbps) * 1000;
    else check(av_opt_set_int(encoder->priv_data, "crf", options.crf.value_or(23), 0), "Set H.264 constant quality");

    video.open("Open libx264");
    video.stream->avg_frame_rate = encoder->framerate;
    video.stream->sample_aspect_ratio = encoder->sample_aspect_ratio;
    auto picture = video.frame;
    picture->format = encoder->pix_fmt;
    picture->width = encoder->width;
    picture->height = encoder->height;
    picture->color_range = encoder->color_range;
    picture->colorspace = encoder->colorspace;
    picture->color_primaries = encoder->color_primaries;
    picture->color_trc = encoder->color_trc;
    check(av_frame_get_buffer(picture, 0), "Allocate H.264 picture");

    scale = sws_getContext(picture->width, picture->height, AV_PIX_FMT_BGR0,
                           picture->width, picture->height, AV_PIX_FMT_YUV420P,
                           SWS_BILINEAR, nullptr, nullptr, nullptr);
    if(!scale) throw std::runtime_error("Create MP4 RGB conversion");
    auto matrix = sws_getCoefficients(SWS_CS_ITU709);
    check(sws_setColorspaceDetails(scale, matrix, 1, matrix, 0, 0, 1 << 16, 1 << 16),
          "Set limited-range BT.709 conversion");
    rgb.resize(size_t(picture->width) * picture->height * 4 + AV_INPUT_BUFFER_PADDING_SIZE);
  }

  auto openAudio(unsigned mixerRate, const Mp4Options& options) -> void {
    audio.allocate(muxer, "aac");
    auto encoder = audio.encoder;
    av_channel_layout_default(&encoder->ch_layout, 2);
    encoder->sample_fmt = AV_SAMPLE_FMT_FLTP;
    encoder->sample_rate = options.audioHz.value_or(mixerRate == 44100 ? 44100 : 48000);
    encoder->bit_rate = int64_t(options.audioKbps.value_or(128)) * 1000;
    encoder->time_base = {1, encoder->sample_rate};
    audio.open("Open AAC");

    const AVChannelLayout stereo = AV_CHANNEL_LAYOUT_STEREO;
    check(swr_alloc_set_opts2(&resample, &encoder->ch_layout, encoder->sample_fmt, encoder->sample_rate,
                    &stereo, AV_SAMPLE_FMT_S16, mixerRate, 0, nullptr), "Configure MP4 audio conversion");
    check(swr_init(resample), "Initialize MP4 audio conversion");
    audioFifo = av_audio_fifo_alloc(encoder->sample_fmt, 2, encoder->frame_size);
    if(!audioFifo) throw std::bad_alloc();

    auto sound = audio.frame;
    check(av_channel_layout_copy(&sound->ch_layout, &encoder->ch_layout), "Set AAC channel layout");
    sound->format = encoder->sample_fmt;
    sound->sample_rate = encoder->sample_rate;
    sound->nb_samples = encoder->frame_size;
    check(av_frame_get_buffer(sound, 0), "Allocate AAC frame");
  }

  auto open(const std::filesystem::path& partial, const VideoFrame& source, unsigned rate, const Mp4Options& options) -> void {
    auto filename = partial.string();
    check(avformat_alloc_output_context2(&muxer, nullptr, "mp4", filename.c_str()), "Create MP4 muxer");
    packet = av_packet_alloc();
    if(!packet) throw std::bad_alloc();

    openVideo(source, options);
    openAudio(rate, options);
    // Negative decode timestamps and AAC priming belong before presentation time zero.
    muxer->avoid_negative_ts = AVFMT_AVOID_NEG_TS_DISABLED;
    check(av_opt_set_int(muxer->priv_data, "use_editlist", 1, 0), "Set MP4 edit lists");
    // A millisecond movie clock would round every audio cut in the edit lists.
    check(av_opt_set_int(muxer->priv_data, "movie_timescale", audio.encoder->sample_rate, 0), "Set sample-aligned MP4 edits");
    if(options.fastStart.value_or(false)) {
      check(av_opt_set(muxer->priv_data, "movflags", "+faststart", 0), "Set MP4 Fast Start");
    }
    check(avio_open(&muxer->pb, filename.c_str(), AVIO_FLAG_WRITE), "Open MP4 output");
    check(avformat_write_header(muxer, nullptr), "Write MP4 header");
  }

  auto encode(Track& track, AVFrame* frame) -> void {
    check(avcodec_send_frame(track.encoder, frame), "Send MP4 media to encoder");
    for(;;) {
      int result = avcodec_receive_packet(track.encoder, packet);
      if(result == AVERROR(EAGAIN) || result == AVERROR_EOF) return;
      check(result, "Read MP4 encoder packet");
      if(&track == &video) {
        // Older FFmpeg versions omit libx264 packet duration. Match by PTS because B-frames reorder.
        auto picture = pictureDurations.extract(packet->pts);
        if(picture.empty()) throw std::runtime_error("H.264 packet has no matching source timestamp");
        packet->duration = picture.mapped();
      }
      av_packet_rescale_ts(packet, track.encoder->time_base, track.stream->time_base);
      packet->stream_index = track.stream->index;
      check(av_interleaved_write_frame(muxer, packet), "Write MP4 packet");
    }
  }

  auto writeVideo(const VideoFrame& source) -> void override {
    auto frame = video.frame;
    check(av_frame_make_writable(frame), "Acquire H.264 picture");
    // Copy into padded storage for swscale and duplicate only odd axes for 4:2:0.
    int pitch = frame->width * 4;
    for(int y = 0; y < frame->height; ++y) {
      auto row = source.pixels + size_t(y / heightScale) * source.pitch;
      auto target = rgb.data() + size_t(y) * pitch;
      if(widthScale == 1) {
        std::memcpy(target, row, pitch);
      } else {
        for(unsigned x = 0; x < source.width; ++x) {
          std::memcpy(target + 8 * x, row + 4 * x, 4);
          std::memcpy(target + 8 * x + 4, row + 4 * x, 4);
        }
      }
    }
    const uint8_t* planes[4] = {rgb.data()};
    const int pitches[4] = {pitch};
    if(sws_scale(scale, planes, pitches, 0, frame->height, frame->data, frame->linesize) != frame->height) {
      throw std::runtime_error("Convert MP4 RGB picture");
    }
    frame->pts = source.pts;
    frame->duration = source.duration;
    if(!pictureDurations.emplace(source.pts, source.duration).second) {
      throw std::runtime_error("Duplicate MP4 video timestamp");
    }
    encode(video, frame);
  }

  auto convertAudio(const uint8_t** input, int count) -> int {
    auto capacity = swr_get_out_samples(resample, count);
    check(capacity, "Size MP4 audio conversion");
    if(!capacity) return 0;
    for(auto& channel : converted) channel.resize(capacity);
    uint8_t* output[] = {reinterpret_cast<uint8_t*>(converted[0].data()), reinterpret_cast<uint8_t*>(converted[1].data())};
    auto samples = swr_convert(resample, output, capacity, input, count);
    check(samples, "Convert MP4 audio");
    void* planes[] = {output[0], output[1]};
    if(av_audio_fifo_write(audioFifo, planes, samples) != samples) throw std::runtime_error("Queue AAC samples");
    return samples;
  }

  auto encodeAudio(bool ending) -> void {
    auto frame = audio.frame;
    auto block = audio.encoder->frame_size;
    while(auto available = av_audio_fifo_size(audioFifo)) {
      if(available < block && !ending) return;
      // The AAC encoder accepts a short last frame and reports its playable length.
      frame->nb_samples = std::min(block, available);
      check(av_frame_make_writable(frame), "Acquire AAC frame");
      void* planes[] = {frame->data[0], frame->data[1]};
      if(av_audio_fifo_read(audioFifo, planes, frame->nb_samples) != frame->nb_samples) {
        throw std::runtime_error("Read queued AAC samples");
      }
      frame->pts = encodedSamples;
      encodedSamples += frame->nb_samples;
      encode(audio, frame);
    }
  }

  auto writeAudio(std::span<const int16_t> stereo, int64_t firstSample) -> void override {
    if(firstSample != mixerSamples) throw std::runtime_error("Discontinuous MP4 audio samples");
    auto count = stereo.size() / 2;
    const auto* samples = reinterpret_cast<const uint8_t*>(stereo.data());
    convertAudio(&samples, count);
    mixerSamples += count;
    encodeAudio(false);
  }

  auto finish() -> void override {
    // Drain each delayed stage in order. Every new part starts with a fresh resampler and AAC edit list.
    while(convertAudio(nullptr, 0)) encodeAudio(false);
    encodeAudio(true);
    encode(video, nullptr);
    if(!pictureDurations.empty()) throw std::runtime_error("H.264 finished before encoding every picture");
    encode(audio, nullptr);
    check(av_write_trailer(muxer), "Finalize MP4");
    check(avio_closep(&muxer->pb), "Close MP4 output");
  }
};

}

auto requireFfmpegMp4() -> void {
  if(!avcodec_find_encoder_by_name("libx264") || !avcodec_find_encoder_by_name("aac")
  || !av_guess_format("mp4", nullptr, nullptr) || !avio_find_protocol_name("file:recording.mp4")) {
    throw std::runtime_error("MP4 recording needs FFmpeg with libx264, AAC, the MP4 muxer and file output.");
  }
}

auto openMp4Part(const std::filesystem::path& path, const VideoFrame& source, unsigned rate, const Mp4Options& options)
-> std::unique_ptr<MoviePart> {
  requireFfmpegMp4();
  auto part = std::make_unique<FfmpegMp4Part>();
  part->open(path, source, rate, options);
  return part;
}

}
