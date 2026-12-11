#if defined(ARES_ENABLE_RECORDING)
#include <charconv>
#include <cmath>
#include <condition_variable>
#include <future>
#include <limits>
#include <numeric>
#include <thread>
#include "../recording/movie.hpp"
#if defined(CORE_SFC)
#include "../recording/snes-video.hpp"
#endif

namespace {
// One worker owns the encoder and its files for the entire take. The producer
// waits for each picture, so it can lend pixels and slow down instead of dropping frames.
class MovieWriter {
public:
  MovieWriter(std::filesystem::path path, unsigned rate, recording::Format format, recording::Mp4Options options)
  : rate(rate), worker([this](std::stop_token stop) { run(stop); }) {
    pendingAudio.reserve(AudioBatch);
    call([&] { movie = std::make_unique<recording::Movie>(std::move(path), rate, format, std::move(options)); });
  }

  auto sampleRate() const -> unsigned { return rate; }
  auto path() -> std::string { return call([&] { return movie->path(); }); }

  auto audio(double left, double right) -> void {
    pendingAudio.push_back({left, right});
    // Deliver long gaps in bounded batches even when no picture arrives to drain the producer.
    if(pendingAudio.size() == AudioBatch) call([&] { flushAudio(); });
  }

  auto video(const recording::VideoFrame& frame) -> void {
    call([&] {
      flushAudio();
      movie->video(frame);
    });
  }

  auto finish(std::optional<std::int64_t> endTick) -> void {
    call([&] {
      flushAudio();
      movie->finish(endTick);
    });
  }

private:
  // Program::Guard serializes producers across UI and emulation. They wait
  // until the writer has consumed the borrowed audio and pixels.
  template<typename Function> auto call(Function function) -> decltype(function()) {
    auto task = std::make_shared<std::packaged_task<decltype(function())()>>(std::move(function));
    auto result = task->get_future();
    {
      std::lock_guard lock(mutex);
      job = [task] { (*task)(); };
    }
    ready.notify_one();
    return result.get();
  }

  auto run(std::stop_token stop) -> void {
    std::unique_lock lock(mutex);
    while(ready.wait(lock, stop, [&] { return bool(job); })) {
      auto work = std::exchange(job, {});
      lock.unlock();
      work();
      lock.lock();
    }
    // Encoder destruction belongs to the same thread as creation and finalization.
    movie.reset();
  }

  auto flushAudio() -> void {
    for(auto [left, right] : pendingAudio) movie->audio(left, right);
    pendingAudio.clear();
  }

  static constexpr size_t AudioBatch = 1024;  // Stereo mixer sample frames.
  const unsigned rate;
  std::vector<std::array<double, 2>> pendingAudio;
  std::unique_ptr<recording::Movie> movie;
  std::mutex mutex;
  std::condition_variable_any ready;
  std::function<void()> job;
  std::jthread worker;
};

std::unique_ptr<MovieWriter> movie;
ares::Node::System movieRoot;
ares::Node::Video::Screen movieScreen;
std::vector<std::uint8_t> moviePixels;
// A start-timed source keeps one picture in moviePixels until its end boundary arrives.
recording::VideoFrame pendingMoviePicture{};
// Origin is a core timestamp. End is relative to that origin, in the same ticks.
u64 movieScreenOrigin = 0;
std::int64_t movieEndTick = 0;
#if defined(CORE_SFC)
recording::SnesVideo snesVideo;
#endif
// A hotkey can arrive while the debugger is stopped partway through a scanline.
bool waitForMovieBoundary = false;

auto mp4SettingError(const char* name, const string& value, const char* choices) -> std::runtime_error {
  return std::runtime_error(std::string("MP4 ") + name + " '" + value.data() + "' is unavailable. Choose " + choices + ".");
}

auto mp4Number(const string& value, const char* name, unsigned min, unsigned max, const char* choices)
-> std::optional<unsigned> {
  if(value == "Auto") return {};
  unsigned number = 0;
  auto end = value.data() + value.size();
  auto parsed = std::from_chars(value.data(), end, number);
  if(parsed.ec != std::errc{} || parsed.ptr != end || number < min || number > max) {
    throw mp4SettingError(name, value, choices);
  }
  return number;
}

auto mp4Toggle(const string& value, const char* name) -> std::optional<bool> {
  if(value == "Auto") return {};
  if(value == "On") return true;
  if(value == "Off") return false;
  throw mp4SettingError(name, value, "Auto, On or Off");
}

// Resolve saved choices once at the beginning of a take, before any part is reserved.
auto readMp4Options() -> recording::Mp4Options {
  using Profile = recording::Mp4Options::Profile;
  auto& value = settings.recording.mp4;
  recording::Mp4Options options;
  options.videoKbps = mp4Number(value.videoKbps, "video bitrate", 250, 100000, "Auto or 250–100000 kb/s");
  #if defined(ARES_MP4_MEDIA_FOUNDATION)
  auto audioChoices = "Auto or 96, 128, 160 or 192 kb/s";
  constexpr unsigned audioRates[] = {96, 128, 160, 192};
  #else
  auto audioChoices = "Auto or 64, 96, 128, 160, 192, 256 or 320 kb/s";
  constexpr unsigned audioRates[] = {64, 96, 128, 160, 192, 256, 320};
  #endif
  options.audioKbps = mp4Number(value.audioKbps, "audio bitrate", 64, 320, audioChoices);
  if(options.audioKbps && std::find(std::begin(audioRates), std::end(audioRates), *options.audioKbps) == std::end(audioRates)) {
    throw mp4SettingError("audio bitrate", value.audioKbps, audioChoices);
  }
  auto rateChoices = "Auto, 44100 or 48000 Hz";
  options.audioHz = mp4Number(value.audioHz, "sample rate", 44100, 48000, rateChoices);
  if(options.audioHz && options.audioHz != 44100 && options.audioHz != 48000) {
    throw mp4SettingError("sample rate", value.audioHz, rateChoices);
  }
  options.keyframeFrames = mp4Number(value.keyframeFrames, "keyframe interval", 1, 600, "Auto or 1–600 frames");
  if(value.profile == "Baseline") options.profile = Profile::Baseline;
  else if(value.profile == "Main") options.profile = Profile::Main;
  else if(value.profile == "High") options.profile = Profile::High;
  else if(value.profile != "Auto") throw mp4SettingError("profile", value.profile, "Auto, Baseline, Main or High");
  options.frameReordering = mp4Toggle(value.frameReordering, "frame reordering");
  options.fastStart = mp4Toggle(value.fastStart, "fast start");
  #if defined(ARES_MP4_MEDIA_FOUNDATION)
  if(options.frameReordering.value_or(false)) {
    throw mp4SettingError("frame reordering", value.frameReordering, "Auto or Off for Media Foundation");
  }
  if(options.fastStart.value_or(false)) {
    throw mp4SettingError("fast start", value.fastStart, "Auto or Off for Media Foundation");
  }
  #else
  if(options.profile == Profile::Baseline && options.frameReordering.value_or(false)) {
    throw std::runtime_error("MP4 Baseline cannot reorder frames. Choose Auto or Off, or choose Main or High profile.");
  }
  #endif
  #if defined(ARES_MP4_FFMPEG)
  options.crf = mp4Number(value.crf, "constant quality", 1, 51, "Auto or a CRF of 1–51");
  if(options.crf && options.videoKbps) {
    throw std::runtime_error("MP4 video bitrate and constant quality both set a rate-control mode. Set one to Auto.");
  }
  if(value.preset != "Auto") {
    constexpr std::string_view presets[] = {"ultrafast", "superfast", "veryfast", "faster", "fast",
      "medium", "slow", "slower", "veryslow", "placebo"};
    auto selected = std::string_view(value.preset.data(), value.preset.size());
    if(std::find(std::begin(presets), std::end(presets), selected) == std::end(presets)) {
      throw mp4SettingError("speed preset", value.preset, "Auto or a libx264 speed preset");
    }
    options.preset = selected;
  }
  #endif
  #if defined(ARES_MP4_MEDIA_FOUNDATION)
  options.quality = mp4Number(value.quality, "constant quality", 1, 100, "Auto or a quality of 1–100");
  options.qualityVsSpeed = mp4Number(value.qualityVsSpeed, "encoding effort", 0, 100, "Auto or an effort of 0–100");
  if(options.quality && options.videoKbps) {
    throw std::runtime_error("MP4 video bitrate and constant quality both set a rate-control mode. Set one to Auto.");
  }
  #endif
  return options;
}

auto detachMovieSource() -> void {
#if defined(CORE_SFC)
  ares::SuperFamicom::nativeVideo = {};
  snesVideo = {};
#endif
  if(movieScreen) movieScreen->setFrameCapture({});
  if(movieRoot) movieRoot->setCaptureDiscontinuity(nullptr);
  movieRoot.reset();
  movieScreen.reset();
  pendingMoviePicture = {};
}

auto movieFailed(const std::exception& error) -> void {
  detachMovieSource();
  program.movieActive = false;
  program.runAheadUpdate();
  auto path = movie->path();
  if(path.empty()) program.showMessage({"Recording failed: ", error.what()});
  else program.showMessage({"Recording failed: ", error.what(), " (", path.c_str(), ")"});
  movie.reset();
}

#if defined(CORE_SFC)
auto captureMovieField(const ares::SuperFamicom::NativeVideoFrame& frame) -> void {
  if(waitForMovieBoundary) {
    waitForMovieBoundary = false;
    return;
  }
  try {
    auto picture = snesVideo.convert(frame);
    movie->video(picture);
    movieEndTick = picture.pts + picture.duration;
  } catch(const std::exception& error) {
    movieFailed(error);
  }
}
#endif

// Own the rendered viewport until the next capture callback overwrites moviePixels.
auto copyMoviePicture(const u32* pixels, u32 pitch, u32 width, u32 height,
                      ares::Core::Video::Screen::FrameTiming timing) -> recording::VideoFrame {
  if(!pixels || !width || !height || pitch % sizeof(u32) || width > pitch / sizeof(u32)) {
    throw std::runtime_error("Recording screen has an invalid viewport");
  }

  // The renderer supplies ARGB words. The writer requires BGRX bytes on every host.
  moviePixels.resize(size_t(width) * height * 4);
  for(u32 y = 0; y < height; y++) {
    auto row = pixels + y * (pitch / sizeof(u32));
    auto dst = moviePixels.data() + size_t(y) * width * 4;
    for(u32 x = 0; x < width; x++) {
      auto pixel = row[x];
      dst[4*x] = pixel;
      dst[4*x+1] = pixel >> 8;
      dst[4*x+2] = pixel >> 16;
      dst[4*x+3] = 0;
    }
  }
  // Express the core's intended display aspect at the stored viewport size.
  auto displayWidth = movieScreen->width() * movieScreen->scaleX() * movieScreen->aspectX();
  auto displayHeight = movieScreen->height() * movieScreen->scaleY() * movieScreen->aspectY();
  if(movieScreen->rotation() == 90 || movieScreen->rotation() == 270) std::swap(displayWidth, displayHeight);
  auto aspectX = displayWidth * height;
  auto aspectY = displayHeight * width;
  constexpr auto ratioLimit = double(std::numeric_limits<long long>::max());
  if(!(aspectX >= 0.5 && aspectX < ratioLimit && aspectY >= 0.5 && aspectY < ratioLimit)) {
    throw std::runtime_error("Recording screen has an invalid display aspect");
  }
  auto aspectWidth = std::llround(aspectX);
  auto aspectHeight = std::llround(aspectY);
  auto divisor = std::gcd(aspectWidth, aspectHeight);
  if(aspectWidth / divisor > std::numeric_limits<int>::max() || aspectHeight / divisor > std::numeric_limits<int>::max()) {
    throw std::runtime_error("Recording screen has an invalid display aspect");
  }
  return {moviePixels.data(), width * 4, width, height, {int(aspectWidth / divisor), int(aspectHeight / divisor)},
    {1, int(timing.ticksPerSecond)}, 0, 0, double(timing.ticksPerSecond) / timing.nominalFrameTicks};
}

auto captureMovieScreen(const u32* pixels, u32 pitch, u32 width, u32 height,
                        ares::Core::Video::Screen::FrameTiming timing) -> void {
  try {
    if(!timing.ticksPerSecond) throw std::runtime_error("Recording screen has no emulated frame clock");
    if(waitForMovieBoundary) {
      // A mid-game start begins at the first complete emulated boundary.
      if(!pixels) return;
      movieScreenOrigin = timing.tick;
      waitForMovieBoundary = false;
      if(!timing.startsPicture) return;
    }
    if(timing.tick < movieScreenOrigin) throw std::runtime_error("Screen capture clock went backwards");
    auto end = std::int64_t(timing.tick - movieScreenOrigin);
    if(timing.startsPicture) {
      // Timing-only callbacks precede the first scanout on a disabled VI.
      // Keep buffering its audio, but wait for real pixels to choose the geometry.
      if(!pendingMoviePicture.pixels && !pixels) return;
      // The next VI boundary determines the duration of the picture we already copied.
      // During inactivity the core sends timing only, so keep that same picture.
      bool first = !pendingMoviePicture.pixels;
      if(!first) {
        if(end <= movieEndTick) throw std::runtime_error("Screen capture clock did not advance");
        pendingMoviePicture.pts = movieEndTick;
        pendingMoviePicture.duration = end - movieEndTick;
        movie->video(pendingMoviePicture);
      }
      if(pixels) pendingMoviePicture = copyMoviePicture(pixels, pitch, width, height, timing);
      if(first && end > 0) {
        // On cold boot, a black lead-in puts the retained audio before the first real scanout.
        std::vector<std::uint8_t> black(moviePixels.size());
        auto lead = pendingMoviePicture;
        lead.pixels = black.data();
        lead.duration = end;
        movie->video(lead);
      }
    } else {
      if(end <= movieEndTick) throw std::runtime_error("Screen capture clock did not advance");
      // A screen without a refresh hint can describe the file using the first measured period.
      if(!timing.nominalFrameTicks) timing.nominalFrameTicks = std::min<std::int64_t>(end - movieEndTick, timing.ticksPerSecond);
      auto picture = copyMoviePicture(pixels, pitch, width, height, timing);
      picture.pts = movieEndTick;
      picture.duration = end - movieEndTick;
      movie->video(picture);
    }
    movieEndTick = end;
  } catch(const std::exception& error) {
    movieFailed(error);
  }
}

auto captureMovieAudio(const double samples[2]) -> void {
  if(!movie || waitForMovieBoundary) return;
  try {
    movie->audio(samples[0], samples[1]);
  } catch(const std::exception& error) {
    movieFailed(error);
  }
}
}

auto Program::startRecording(bool fromBoot) -> void {
  Program::Guard guard;
  if(!emulator || !emulator->root || rewinding) {
    showMessage("Recording requires a forward-running game");
    return;
  }
  #if defined(CORE_SFC)
  bool nativeSnes = emulator->root->name() == "Super Famicom";
  #else
  bool nativeSnes = false;
  #endif
  if(!nativeSnes && screens.empty()) {
    showMessage("Recording requires an attached screen");
    return;
  }
  try {
    auto selection = recordFormatOverride ? recordFormatOverride : settings.recording.format;
    auto format = recording::selectFormat({selection.data(), selection.size()});
    auto options = format == recording::Format::Mp4 ? readMp4Options() : recording::Mp4Options{};
    auto suffix = recording::extension(format);
    string filename = emulator->locate({Location::notsuffix(emulator->game->location), " ",
      chrono::local::datetime().transform(":", "-"), suffix}, suffix, settings.paths.screenshots);
    movie = std::make_unique<MovieWriter>(std::filesystem::u8path(filename.data()), ruby::audio.frequency(), format, options);
  } catch(const std::exception& error) {
    showMessage({"Cannot start recording: ", error.what()});
    return;
  }
  waitForMovieBoundary = !fromBoot;
  movieEndTick = 0;
  if(!nativeSnes) {
    movieScreenOrigin = 0;
    // Follow the primary rendered screen for the take. Detaching it finalizes
    // the current file before another screen can supply unrelated pictures.
    movieScreen = screens.front();
    movieRoot = emulator->root;
    movieRoot->setCaptureDiscontinuity([] { program.stopRecording(); });
    movieScreen->setFrameCapture({captureMovieScreen, [] { program.stopRecording(); }});
  }
#if defined(CORE_SFC)
  else {
    ares::SuperFamicom::nativeVideo = {captureMovieField, [] { program.stopRecording(); }};
  }
#endif
  movieActive = true;
  runAheadUpdate();
  if(fromBoot) recordNextGame = false;
  showMessage("Recording video and audio");
}

auto Program::stopRecording() -> void {
  Program::Guard guard;
  if(!movie) return;
  auto endTick = movieEndTick;
  detachMovieSource();
  movieActive = false;
  runAheadUpdate();
  try {
    movie->finish(endTick);
    auto path = movie->path();
    if(path.empty()) showMessage("Recording stopped before the first frame");
    else showMessage({"Saved recording: ", path.c_str()});
    movie.reset();
  } catch(const std::exception& error) {
    movieFailed(error);
  }
}

auto Program::toggleRecording() -> void {
  Program::Guard guard;
  if(movie) stopRecording();
  else if(emulator) startRecording(false);
  else recordNextGame = !recordNextGame;
}
#endif
