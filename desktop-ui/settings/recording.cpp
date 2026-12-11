namespace {

// Preserve a saved choice from another build so the user can select a supported replacement.
auto recordingChoices(ComboButton& button, string& setting, std::initializer_list<const char*> choices) -> void {
  button.reset();
  bool found = false;
  for(auto value : choices) {
    ComboButtonItem item{&button};
    item.setText(value);
    if(setting == value) {
      item.setSelected();
      found = true;
    }
  }
  if(!found) ComboButtonItem{&button}.setText(setting).setSelected();
  button.onChange([&button, &setting] {
    Program::Guard guard;
    setting = button.selected().text();
  });
}

}

auto RecordingSettings::construct() -> void {
  setCollapsible();
  setVisible(false);
  setPadding(12_sx, 0);

  formatLabel.setText("Format");
  #if defined(ARES_ENABLE_MP4)
  #if defined(ARES_MP4_FFMPEG)
  encoder.setText("MP4 encoding · FFmpeg libx264 and AAC").setFont(Font().setBold());
  #elif defined(ARES_MP4_MEDIA_FOUNDATION)
  encoder.setText("MP4 encoding · Media Foundation H.264 and AAC").setFont(Font().setBold());
  #else
  encoder.setText("MP4 encoding · Apple H.264 and AAC").setFont(Font().setBold());
  #endif
  videoLabel.setText("Video bitrate (kb/s)");
  audioLabel.setText("Audio bitrate (kb/s)");
  rateLabel.setText("Audio sample rate (Hz)");
  profileLabel.setText("H.264 profile");
  keyframeLabel.setText("Keyframe interval (frames)");
  reorderLabel.setText("Frame reordering");
  fastStartLabel.setText("Fast start");
  videoKbps.onChange([&] {
    Program::Guard guard;
    settings.recording.mp4.videoKbps = videoKbps.text();
  });
  keyframeFrames.onChange([&] {
    Program::Guard guard;
    settings.recording.mp4.keyframeFrames = keyframeFrames.text();
  });
  #if defined(ARES_MP4_FFMPEG)
  crfLabel.setText("Constant quality (CRF 1–51)");
  presetLabel.setText("H.264 speed preset");
  crf.onChange([&] {
    Program::Guard guard;
    settings.recording.mp4.crf = crf.text();
  });
  #endif
  #if defined(ARES_MP4_MEDIA_FOUNDATION)
  qualityLabel.setText("Constant quality (1–100)");
  effortLabel.setText("Encoding effort (0–100)");
  quality.onChange([&] {
    Program::Guard guard;
    settings.recording.mp4.quality = quality.text();
  });
  qualityVsSpeed.onChange([&] {
    Program::Guard guard;
    settings.recording.mp4.qualityVsSpeed = qualityVsSpeed.text();
  });
  #endif
  advanced.setCollapsible().setVisible(false);
  showAdvanced.setText("Advanced").onToggle([&] { advanced.setVisible(showAdvanced.checked()); });
  #endif
}

auto RecordingSettings::refresh() -> void {
  recordingChoices(format, settings.recording.format, {"Auto",
    #if defined(ARES_ENABLE_FFV1)
    "FFV1",
    #endif
    #if defined(ARES_ENABLE_MP4)
    "MP4",
    #endif
  });
  #if defined(ARES_ENABLE_MP4)
  auto& options = settings.recording.mp4;
  videoKbps.setText(options.videoKbps);
  keyframeFrames.setText(options.keyframeFrames);
  #if defined(ARES_MP4_MEDIA_FOUNDATION)
  recordingChoices(audioKbps, options.audioKbps, {"Auto", "96", "128", "160", "192"});
  quality.setText(options.quality);
  qualityVsSpeed.setText(options.qualityVsSpeed);
  #else
  recordingChoices(audioKbps, options.audioKbps, {"Auto", "64", "96", "128", "160", "192", "256", "320"});
  #endif
  recordingChoices(rate, options.audioHz, {"Auto", "44100", "48000"});
  recordingChoices(profile, options.profile, {"Auto", "Baseline", "Main", "High"});
  #if defined(ARES_MP4_MEDIA_FOUNDATION)
  recordingChoices(reorder, options.frameReordering, {"Auto", "Off"});
  recordingChoices(fastStart, options.fastStart, {"Auto", "Off"});
  #else
  recordingChoices(reorder, options.frameReordering, {"Auto", "Off", "On"});
  recordingChoices(fastStart, options.fastStart, {"Auto", "Off", "On"});
  #endif
  #if defined(ARES_MP4_FFMPEG)
  crf.setText(options.crf);
  recordingChoices(preset, options.preset, {"Auto", "ultrafast", "superfast", "veryfast", "faster", "fast",
    "medium", "slow", "slower", "veryslow", "placebo"});
  #endif
  #endif
}
