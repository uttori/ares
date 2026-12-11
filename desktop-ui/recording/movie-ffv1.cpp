#include "movie-part.hpp"
#include <cstring>
#include <stdexcept>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/mathematics.h>
}

namespace recording {
namespace fs = std::filesystem;

auto ffv1Available() -> bool {
  return avcodec_find_encoder(AV_CODEC_ID_FFV1) && av_guess_format("matroska", nullptr, nullptr)
    && avio_find_protocol_name("file:recording.mkv");
}

static auto check(int result, const char* operation) -> void {
  if(result >= 0) return;
  char message[AV_ERROR_MAX_STRING_SIZE]{};
  av_strerror(result, message, sizeof(message));
  throw std::runtime_error(std::string(operation) + ": " + message);
}

struct Ffv1Part final : MoviePart {
  AVFormatContext* format = nullptr;
  AVCodecContext* encoder = nullptr;
  AVFrame* picture = nullptr;
  AVPacket* packet = nullptr;
  AVStream *video = nullptr, *audio = nullptr;

  ~Ffv1Part() override {
    if(format && format->pb) avio_closep(&format->pb);
    av_packet_free(&packet);
    av_frame_free(&picture);
    avcodec_free_context(&encoder);
    avformat_free_context(format);
  }

  auto open(const fs::path& partial, const VideoFrame& src, unsigned rate) -> void {
    check(avformat_alloc_output_context2(&format, nullptr, "matroska", nullptr), "Matroska");
    auto codec = avcodec_find_encoder(AV_CODEC_ID_FFV1);
    if(!codec) throw std::runtime_error("FFmpeg has no FFV1 encoder");
    encoder = avcodec_alloc_context3(codec);
    video = avformat_new_stream(format, nullptr);
    audio = avformat_new_stream(format, nullptr);
    picture = av_frame_alloc();
    packet = av_packet_alloc();
    if(!encoder || !video || !audio || !picture || !packet) throw std::bad_alloc();
    encoder->width = src.width;
    encoder->height = src.height;
    encoder->pix_fmt = AV_PIX_FMT_BGR0;
    encoder->time_base = {src.timeBase.numerator, src.timeBase.denominator};
    video->sample_aspect_ratio = encoder->sample_aspect_ratio = {src.pixelAspect.numerator, src.pixelAspect.denominator};
    encoder->level = 3;
    encoder->thread_count = 1;
    encoder->flags |= AV_CODEC_FLAG_GLOBAL_HEADER;
    check(avcodec_open2(encoder, codec, nullptr), "Open FFV1");
    check(avcodec_parameters_from_context(video->codecpar, encoder), "Video stream");
    video->time_base = encoder->time_base;
    // Keep the nominal frame rate for editors while retaining the source's per-picture timing.
    video->avg_frame_rate = av_d2q(src.nominalFrameRate, 1000000);
    audio->time_base = {1, int(rate)};
    auto pcm = audio->codecpar;
    pcm->codec_type = AVMEDIA_TYPE_AUDIO;
    pcm->codec_id = AV_CODEC_ID_PCM_S16LE;
    pcm->format = AV_SAMPLE_FMT_S16;
    pcm->sample_rate = rate;
    pcm->bits_per_coded_sample = 16;
    pcm->block_align = 4;
    av_channel_layout_default(&pcm->ch_layout, 2);
    picture->format = encoder->pix_fmt;
    picture->width = encoder->width;
    picture->height = encoder->height;
    check(av_frame_get_buffer(picture, 0), "Allocate video frame");
    auto filename = partial.u8string();
    check(avio_open(&format->pb, reinterpret_cast<const char*>(filename.c_str()), AVIO_FLAG_WRITE), "Open output");
    check(avformat_write_header(format, nullptr), "Write Matroska header");
  }

  auto encode(AVFrame* frame) -> void {
    check(avcodec_send_frame(encoder, frame), "Encode FFV1");
    for(;;) {
      int result = avcodec_receive_packet(encoder, packet);
      if(result == AVERROR(EAGAIN) || result == AVERROR_EOF) return;
      check(result, "Read FFV1 packet");
      if(frame) packet->duration = frame->duration;
      av_packet_rescale_ts(packet, encoder->time_base, video->time_base);
      packet->stream_index = video->index;
      check(av_interleaved_write_frame(format, packet), "Write video");
    }
  }

  auto writeVideo(const VideoFrame& src) -> void override {
    check(av_frame_make_writable(picture), "Acquire video frame");
    // The source can reuse its buffer as soon as the callback returns.
    for(unsigned y = 0; y < src.height; y++) {
      std::memcpy(picture->data[0] + y * picture->linesize[0], src.pixels + y * src.pitch, src.width * 4);
    }
    picture->pts = src.pts;
    picture->duration = src.duration;
    encode(picture);
  }

  auto writeAudio(std::span<const int16_t> stereo, int64_t firstSample) -> void override {
    auto frames = stereo.size() / 2;
    check(av_new_packet(packet, int(frames * 4)), "Allocate PCM packet");
    for(size_t i = 0; i < stereo.size(); i++) {
      uint16_t sample = stereo[i];
      packet->data[2*i] = uint8_t(sample);
      packet->data[2*i+1] = uint8_t(sample >> 8);
    }
    packet->pts = packet->dts = firstSample;
    packet->duration = frames;
    packet->stream_index = audio->index;
    av_packet_rescale_ts(packet, {1, int(rate)}, audio->time_base);
    check(av_interleaved_write_frame(format, packet), "Write audio");
  }

  auto finish() -> void override {
    encode(nullptr);
    check(av_write_trailer(format), "Finalize Matroska");
    check(avio_closep(&format->pb), "Close recording");
  }

  unsigned rate = 0;
};

auto openFfv1Part(const fs::path& partial, const VideoFrame& src, unsigned rate) -> std::unique_ptr<MoviePart> {
  auto part = std::make_unique<Ffv1Part>();
  part->rate = rate;
  part->open(partial, src, rate);
  return part;
}

}
