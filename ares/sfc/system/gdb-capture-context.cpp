// The companion owns sparse visuals, serial controller evidence, a portable
// synchronized state, and an independent full-capture graphics stream. It never
// changes the instruction ACT2 dictionary or presents WRAM differences as writes.
u64 cartridgeCaptureEpoch = 0;
namespace {
struct CaptureContext {
  std::filesystem::path directory;
  std::ofstream inputs, milestones;
  std::ifstream replayInputs, replayChecker;
  std::ofstream checkerInputs, dspPorts, assets;
  u64 assetRows = 0;
  ares_capture::Capture audio;
  ares_capture::FileCapture audioFile;
  ares_capture::Capture processor;
  ares_capture::FileCapture processorFile;
  u64 dspRows = 0;
  u64 nextProcessorEpoch = 0;
  ares_capture::Capture graphics;
  ares_capture::FileCapture graphicsFile;
  std::string session, identity, startPosition, endPosition;
  bool prepared = false, recording = false, stopping = false, replaying = false;
  bool replayFailed = false;
  std::vector<u8> replayEndWram;
  u64 startClock = 0, endClock = 0, nextScreenshot = 0;
  u32 pictures = 0;

  auto path(const char* name) const -> std::string { return (directory / name).string(); }
  auto machine(bool includeDsp = true) const -> std::string {
    std::string checker;
    if(cartridge.information.board == "NUS-CHECKER")
      checker = std::getenv("UTTORI_CHECKER_BOARD") ? ",\"checkerInputs\":\"fixture\"" : ",\"checkerInputs\":\"panel\"";
    std::string dsp;
    if(includeDsp && cartridge.has.NECDSP && necdsp.revision == NECDSP::Revision::uPD7725 && necdsp.dsp1Firmware)
      dsp = ",\"dsp1Firmware\":\"" + std::string(necdsp.dsp1Firmware.data()) + "\"";
    if(includeDsp && cartridge.has.ARMDSP)
      dsp = ",\"st018Firmware\":\"" + std::string(armdsp.firmwareHash.data()) + "\"";
    return std::string("{\"region\":\"") + (Region::PAL() ? "PAL" : "NTSC") +
      "\",\"accuratePpu\":" + (ppu.accurate ? "true" : "false") + checker + dsp + "}";
  }
  auto frameClocks() const -> u64 { return 1364 * (Region::PAL() ? 312 : 262); }
  auto position() const -> std::string {
    auto& capture = nall::GDB::server.capture;
    return "{\"masterClock\":\"" + std::to_string(cpu.captureClock) +
      "\",\"relativeClock\":\"" + std::to_string(cpu.captureClock - startClock) +
      "\",\"instructionOrdinal\":\"" + std::to_string(capture.instructionCount()) +
      "\",\"eventThrough\":\"" + std::to_string(capture.eventCount()) +
      "\",\"pc\":" + std::to_string(u32(cpu.r.pc.d)) + "}";
  }
  static auto write(const std::string& file, const void* data, size_t size) -> void {
    std::ofstream out(file, std::ios::binary | std::ios::trunc);
    out.write(static_cast<const char*>(data), size);
    out.close();
    if(!out) throw std::runtime_error("context-write");
  }
  auto writeText(const char* name, const std::string& text) -> void { write(path(name), text.data(), text.size()); }
  auto wram(const char* name) -> void {
    // Physical storage bypasses MMIO, aliases, trace hooks and all bus side effects.
    static_assert(sizeof(cpu.wram) == 131072);
    write(path(name), cpu.wram, sizeof(cpu.wram));
  }
  auto screenshot(const std::string& labelHex) -> void {
    u32 width = 0, height = 0;
    std::array<u64, 2> imageMarker{};
    auto pixels = ppu.screen()->capturePixels(width, height, imageMarker);
    std::string file;
    if(!pixels.empty()) {
      file = "screen-" + std::to_string(pictures) + ".png";
      if(!Encode::PNG::RGB8((directory / file).string().c_str(), pixels.data(), width * 4, width, height))
        throw std::runtime_error("context-screenshot");
    }
    // Before the first presented frame, retain an explicit unavailable milestone.
    // The screenshot is the last presented viewport, not an invented mid-scanline image.
    milestones << "{\"labelHex\":\"" << labelHex << "\",\"image\":\"" << file
      << "\",\"imageTiming\":\"last-presented-frame\",\"imageMasterClock\":\"" << imageMarker[0]
      << "\",\"imageInstructionOrdinal\":\"" << imageMarker[1] << "\",\"position\":" << position() << "}\n";
    milestones.flush();
    if(!milestones) throw std::runtime_error("context-milestone");
    ++pictures;
  }
  auto service() -> void {
    audioFile.service(audio);
    processorFile.service(processor);
    graphicsFile.service(graphics);
    if(recording && (audio.incomplete() || processor.incomplete() || graphics.incomplete() || nall::GDB::server.capture.incomplete())) {
      smp.captureEpoch = 0; smp.upload.reset();
      cartridgeCaptureEpoch = 0;
      recording = false;
      nall::GDB::server.capture.fail("context-incomplete");
      necdsp.tracePorts = armdsp.tracePorts = false; assets.close(); dspPorts.close(); inputs.close(); checkerInputs.close(); milestones.close();
    }
  }
  // Called before reportPC acknowledges a CPU boundary, including WAI/STP idle.
  // Graphics shares the primary stop boundary; its bounded writer applies
  // backpressure throughout the scene instead of imposing an early frame limit.
  auto boundary() -> bool {
    if(replaying) {
      if(cpu.captureClock >= endClock || replayFailed) {
        replaying = false;
        bool consumed = replayInputs.peek() == std::char_traits<char>::eof();
        if(replayChecker.is_open()) {
          consumed &= replayChecker.peek() == std::char_traits<char>::eof();
          replayChecker.close();
        }
        replayInputs.close();
        replayFailed |= cpu.captureClock != endClock || !consumed ||
          !std::equal(replayEndWram.begin(), replayEndWram.end(), reinterpret_cast<const u8*>(cpu.wram));
        return true;
      }
    }
    if(!recording) return false;
    if(cpu.captureClock >= nextScreenshot && pictures < 25) {
      try { screenshot("6175746f"); }
      catch(...) { nall::GDB::server.capture.fail("context-screenshot"); return true; }
      nextScreenshot = cpu.captureClock + 300 * frameClocks();
    }
    return false;
  }
  auto input(u8 port, u8 value) -> u8 {
    if(!recording && !replaying) return value;
    // Fixed 18-byte little-endian rows: absolute master clock, instruction
    // ordinal, port (0/1), and the two bits actually consumed by the console.
    std::array<u8, 18> row{};
    if(replaying) {
      replayInputs.read(reinterpret_cast<char*>(row.data()), row.size());
      u64 clock = 0;
      for(unsigned i = 0; i < 8; ++i) clock |= u64(row[i]) << (i * 8);
      if(!replayInputs || clock != cpu.captureClock || row[16] != port || row[17] > 3) {
        replayFailed = true;
        return 0;
      }
      return row[17];
    }
    u64 ordinal = nall::GDB::server.capture.instructionCount();
    for(unsigned i = 0; i < 8; ++i) {
      row[i] = cpu.captureClock >> (i * 8); row[i + 8] = ordinal >> (i * 8);
    }
    row[16] = port; row[17] = value;
    inputs.write(reinterpret_cast<char*>(row.data()), row.size());
    if(!inputs) nall::GDB::server.capture.fail("context-input-write");
    return value;
  }
  // Keep cartridge inputs separate from $4016/$4017 serial samples. A clock and bus address
  // on each byte detect both a divergent guest and a truncated or reordered recording.
  auto checkerInput(u32 address, u8 value) -> u8 {
    if(!recording && !replaying) return value;
    std::array<u8, 12> row{};
    for(unsigned i = 0; i < 8; ++i) row[i] = cpu.captureClock >> (8 * i);
    for(unsigned i = 0; i < 3; ++i) row[8 + i] = address >> (8 * i);
    if(replaying) {
      std::array<u8, 12> saved{};
      replayChecker.read(reinterpret_cast<char*>(saved.data()), saved.size());
      if(!replayChecker || !std::equal(row.begin(), row.end() - 1, saved.begin())) replayFailed = true;
      return saved.back();
    }
    row.back() = value;
    checkerInputs.write(reinterpret_cast<char*>(row.data()), row.size());
    if(!checkerInputs) nall::GDB::server.capture.fail("checker-input-write");
    return value;
  }

  auto abort() -> void {
    smp.captureEpoch = 0; smp.upload.reset();
    if(audioFile.owns()) {
      audioFile.command(audio, "abort:" + audio.sessionId(), true);
      audioFile = {};
    }
    cartridgeCaptureEpoch = 0;
    // Private writers have no external release handle. Join their cancelled I/O before rearming.
    if(processorFile.owns()) {
      processorFile.command(processor, "abort:" + processor.sessionId(), true);
      processorFile = {};
    }
    nall::GDB::server.capture.graphics = nullptr;
    if(graphicsFile.owns()) {
      graphicsFile.command(graphics, "abort:" + graphics.sessionId(), true);
      graphicsFile = {};
    }
    necdsp.tracePorts = armdsp.tracePorts = false; assets.close(); dspPorts.close(); inputs.close(); checkerInputs.close(); milestones.close(); replayInputs.close(); replayChecker.close();
    if(ppu.implementation && ppu.screen()) ppu.screen()->setCaptureMarker({});
    prepared = recording = stopping = replaying = false;
  }
};
CaptureContext captureContext;

auto contextDecode(const string& value) -> std::string {
  if(value.size() % 2 || value.size() > 8192) throw std::runtime_error("context-text");
  std::string decoded;
  for(u32 i = 0; i < value.size(); i += 2) {
    auto nibble = [](char c) -> unsigned {
      if(c >= '0' && c <= '9') return c - '0';
      if(c >= 'a' && c <= 'f') return c - 'a' + 10;
      throw std::runtime_error("context-hex");
    };
    char byte = nibble(value[i]) * 16 + nibble(value[i + 1]);
    if(!byte) throw std::runtime_error("context-null");
    decoded.push_back(byte);
  }
  return decoded;
}
auto contextHex(const std::string& text) -> std::string {
  std::string result;
  for(unsigned char c : text) { result += "0123456789abcdef"[c >> 4]; result += "0123456789abcdef"[c & 15]; }
  return result;
}
auto captureContextCommand(const string& request) -> string {
  auto fields = nall::split(request, ":");
  auto& context = captureContext;
  auto& capture = nall::GDB::server.capture;
  std::string state;
  try {
    if(fields.size() == 1 && fields[0] == "abort") { context.abort(); state = "aborted"; }
    else if(fields.size() == 5 && (fields[0] == "prepare" || fields[0] == "replay" || fields[0] == "restore")) {
      if(capture.active() || capture.pendingInstruction() || context.recording || context.replaying || context.graphicsFile.owns() || context.processorFile.owns() || context.audioFile.owns()) return "E09";
      context.abort();
      context.graphics = {};
      context.processor = {};
      context.audio = {};
      for(auto* port : {&controllerPort1, &controllerPort2}) {
        if(!port->device) continue;
        auto name = port->device->node->name();
        if(name == "NUS Checker Panel" && port == &controllerPort1 && cartridge.information.board == "NUS-CHECKER") continue;
        if(name != "Gamepad" && name != "Rumble Gamepad") return "E11";
      }
      context.directory = std::filesystem::u8path(contextDecode(fields[1]));
      if(!context.directory.is_absolute()) return "E02";
      context.identity = contextDecode(fields[2]) + "\n" + contextDecode(fields[3]) + "\n" + contextDecode(fields[4]) + "\n";
      if(fields[0] == "prepare") {
        if(!std::filesystem::create_directory(context.directory)) return "E03";
        // Synchronize BEFORE arming either stream. The CPU remains at its stopped
        // instruction; snapshots and trace start describe the resulting safe state.
        auto state = system.serialize(true);
        if(!state.size()) throw std::runtime_error("context-state");
        CaptureContext::write(context.path("start.bst"), state.data(), state.size());
        context.writeText("identity.txt", context.identity);
        context.writeText("machine.json", context.machine());
        context.startClock = cpu.captureClock;
        context.writeText("start-clock.txt", std::to_string(context.startClock));
        context.wram("wram-start.bin");
        context.prepared = true;
        return "prepared";
      }
      std::ifstream identityFile(context.path("identity.txt"), std::ios::binary);
      std::string actual((std::istreambuf_iterator<char>(identityFile)), {});
      if(actual != context.identity) return "E04";
      std::ifstream machineFile(context.path("machine.json"), std::ios::binary);
      std::string machine((std::istreambuf_iterator<char>(machineFile)), {});
      // Older DSP-1 recordings predate the firmware descriptor; their ROM and state checks still apply.
      if(machine != context.machine() && machine != context.machine(false)) return "E04";
      auto stateSize = std::filesystem::file_size(context.path("start.bst"));
      if(stateSize < 538 || stateSize > 32 * 1024 * 1024) return "E05";
      auto bytes = file::read(context.path("start.bst").c_str());
      if(bytes.size() != stateSize) return "E05";
      std::ifstream start(context.path("start-clock.txt"));
      if(!(start >> context.startClock)) return "E07";
      std::ifstream end(context.path("end-clock.txt"));
      if(!(end >> context.endClock) || context.endClock < context.startClock) return "E07";
      if(std::filesystem::file_size(context.path("wram-end.bin")) != 131072) return "E07";
      auto endWram = file::read(context.path("wram-end.bin").c_str());
      context.replayEndWram.assign(endWram.begin(), endWram.end());
      serializer saved(bytes.data(), bytes.size());
      if(!system.unserialize(saved)) return "E06";
      // Capture clocks are debugger metadata, not part of ares's state schema.
      // Restore the retained epoch without changing the emulator save format.
      cpu.captureClock = context.startClock;
      if(fields[0] == "restore") return "restored";
      context.replayInputs.open(context.path("inputs.bin"), std::ios::binary);
      if(!context.replayInputs) return "E08";
      if(cartridge.information.board == "NUS-CHECKER") {
        context.replayChecker.open(context.path("checker-inputs.bin"), std::ios::binary);
        if(!context.replayChecker) return "E08";
      }
      context.replaying = true; context.replayFailed = false;
      state = "replaying";
    } else if(fields.size() == 2 && fields[0] == "start") {
      if(!context.prepared || !capture.active() || capture.eventCount() || fields[1] != capture.sessionId().c_str() || cpu.captureClock != context.startClock) return "E09";
      context.session = capture.sessionId();
      context.startPosition = context.position();
      if(cartridge.information.board == "NUS-CHECKER") {
        context.checkerInputs.open(context.path("checker-inputs.bin"), std::ios::binary);
        if(!context.checkerInputs) throw std::runtime_error("checker-input-open");
      }
      context.inputs.open(context.path("inputs.bin"), std::ios::binary);
      context.milestones.open(context.path("milestones.jsonl"));
      if(!context.inputs || !context.milestones) throw std::runtime_error("context-open");
      ppu.screen()->setCaptureMarker([] { return std::array<u64, 2>{cpu.captureClock, nall::GDB::server.capture.instructionCount()}; });
      context.pictures = 0;
      context.screenshot("7374617274");
      context.nextScreenshot = cpu.captureClock + 300 * context.frameClocks();
      if(!capture.busScope()) {
        context.assets.open(context.path("device-assets.bin"), std::ios::binary);
        if(!context.assets) throw std::runtime_error("device-assets-open");
        context.assetRows = 0;
        const bool dsp1 = cartridge.has.NECDSP && necdsp.revision == NECDSP::Revision::uPD7725 && necdsp.dsp1Firmware;
        if(dsp1 || cartridge.has.ARMDSP) {
          context.dspPorts.open(context.path(dsp1 ? "dsp1-ports.bin" : "st018-ports.bin"), std::ios::binary);
          if(!context.dspPorts) throw std::runtime_error("cartridge-ports-open");
          context.dspRows = 0;
          necdsp.tracePorts = dsp1;
          armdsp.tracePorts = cartridge.has.ARMDSP;
        }
        auto clocks = capture.clockRatio(); context.graphics.clockRate(clocks.first, clocks.second);
        auto identity = nall::split(context.identity.c_str(), "\n");
        auto response = context.graphicsFile.command(context.graphics,
          "start:8388608:bus-ppu:" + contextHex(context.path("graphics.act2")) + ":" + std::string(identity[0].data()) +
          ":" + contextHex(identity[1].data()) + ":" + contextHex(identity[2].data()), true);
        if(response.empty() || response[0] != '{') throw std::runtime_error("context-graphics");
        capture.graphics = &context.graphics;
        context.audio.cartridgeProfile = ares_capture::Capture::CartridgeProfile::SPC700;
        context.audio.clockRate(clocks.first, clocks.second);
        auto audio = context.audioFile.command(context.audio,
          "start:8388608:instructions:" + contextHex(context.path("spc700.act2")) + ":" + std::string(identity[0].data()) +
          ":" + contextHex(identity[1].data()) + ":" + contextHex(identity[2].data()), true);
        if(audio.empty() || audio[0] != '{') throw std::runtime_error("context-audio");
        smp.upload = std::make_unique<SMP::UploadTrace>();
        smp.captureEpoch = ++context.nextProcessorEpoch;
        if(cartridge.has.SuperFX || cartridge.has.SA1 || cartridge.has.HitachiDSP) {
          using Profile = ares_capture::Capture::CartridgeProfile;
          context.processor.cartridgeProfile = cartridge.has.SA1 ? Profile::SA1 : Profile::SuperFX;
          const char* archive = cartridge.has.SA1 ? "sa1.act2" : "superfx.act2";
          if(cartridge.has.HitachiDSP) {
            context.processor.cartridgeProfile = Profile::Cx4;
            archive = "cx4.act2";
            hitachidsp.cacheTrace = {};
          }
          context.processor.clockRate(clocks.first, clocks.second);
          auto started = context.processorFile.command(context.processor,
            "start:8388608:instructions:" + contextHex(context.path(archive)) + ":" + std::string(identity[0].data()) +
            ":" + contextHex(identity[1].data()) + ":" + contextHex(identity[2].data()), true);
          if(started.empty() || started[0] != '{') throw std::runtime_error("context-processor");
          cartridgeCaptureEpoch = ++context.nextProcessorEpoch;
        }
      }
      context.recording = true; context.prepared = false;
      state = "recording";
    } else if(fields.size() == 3 && fields[0] == "mark") {
      if(!context.recording || fields[1] != context.session.c_str()) return "E09";
      contextDecode(fields[2]);
      context.screenshot(fields[2].data()); state = "recording";
    } else if(fields.size() == 2 && fields[0] == "stop") {
      if((!context.recording && !context.stopping) || fields[1] != context.session.c_str()) return "E09";
      if(context.recording) {
        cartridgeCaptureEpoch = 0;
        smp.captureEpoch = 0; smp.upload.reset();
        if(context.audio.active()) context.audioFile.command(context.audio, "stop:" + context.audio.sessionId(), true);
        if(context.processor.active()) context.processorFile.command(context.processor, "stop:" + context.processor.sessionId(), true);
        necdsp.tracePorts = armdsp.tracePorts = false;
        if(context.assets.is_open()) {
          context.assets.close();
          if(!context.assets) throw std::runtime_error("device-assets-close");
        }
        if(context.dspPorts.is_open()) {
          context.dspPorts.close();
          if(!context.dspPorts) throw std::runtime_error("cartridge-ports-close");
        }
        context.endClock = cpu.captureClock;
        context.endPosition = context.position();
        context.wram("wram-end.bin"); context.screenshot("656e64");
        if(context.checkerInputs.is_open()) {
          context.checkerInputs.close();
          if(!context.checkerInputs) throw std::runtime_error("checker-input-close");
        }
        context.inputs.close(); context.milestones.close();
        if(!context.inputs || !context.milestones) throw std::runtime_error("context-close");
        context.writeText("end-clock.txt", std::to_string(context.endClock));
        if(context.graphics.active()) context.graphicsFile.command(context.graphics, "stop:" + context.graphics.sessionId(), true);
        context.recording = false; context.stopping = true;
      }
      context.service();
      if(context.audio.incomplete()) throw std::runtime_error("context-audio-incomplete");
      if(context.processor.incomplete()) throw std::runtime_error("context-processor-incomplete");
      if(context.graphics.incomplete()) throw std::runtime_error("context-graphics-incomplete");
      if(context.graphicsFile.owns() || context.processorFile.owns() || context.audioFile.owns()) return "draining";
      std::string processorBoundary;
      if(!context.processor.sessionId().empty()) {
        std::string chip = context.processor.cartridgeProfile == ares_capture::Capture::CartridgeProfile::SA1 ? "sa1" : "superfx";
        if(context.processor.cartridgeProfile == ares_capture::Capture::CartridgeProfile::Cx4) chip = "cx4";
        processorBoundary = ",\"" + chip + "Session\":\"" + context.processor.sessionId() +
          "\",\"" + chip + "EventThrough\":\"" + std::to_string(context.processor.eventCount()) + "\"";
      }
      if(!context.audio.sessionId().empty()) {
        processorBoundary += ",\"spc700Session\":\"" + context.audio.sessionId() + "\",\"spc700EventThrough\":\"" + std::to_string(context.audio.eventCount()) + "\"";
      }
      if(!capture.busScope() && cartridge.has.NECDSP && necdsp.revision == NECDSP::Revision::uPD7725 && necdsp.dsp1Firmware)
        processorBoundary += ",\"dsp1PortRows\":\"" + std::to_string(context.dspRows) + "\"";
      if(!capture.busScope() && cartridge.has.ARMDSP)
        processorBoundary += ",\"st018PortRows\":\"" + std::to_string(context.dspRows) + "\"";
      if(!capture.busScope())
        processorBoundary += ",\"deviceAssetRows\":\"" + std::to_string(context.assetRows) + "\"";
      context.writeText("boundaries.json", "{\"session\":\"" + context.session + "\",\"start\":" + context.startPosition +
        ",\"end\":" + context.endPosition + ",\"graphicsSession\":\"" + context.graphics.sessionId() + "\"" +
        processorBoundary + ",\"graphicsWindowFrames\":null}\n");
      capture.graphics = nullptr;
      ppu.screen()->setCaptureMarker({});
      context.stopping = false;
      state = "complete";
    } else if(fields.size() == 1 && fields[0] == "status") {
      if(context.replayFailed) return "replay-diverged";
      state = context.replaying ? "replaying" : "idle";
    } else return "E01";
  } catch(...) {
    capture.fail("context-io-or-state"); context.abort(); return "E10";
  }
  return state.c_str();
}
}

// Wait only for disk ownership while the machine is stationary. Advancing CPU clocks
// here would change the program being observed.
static auto readyCartridgeCapture() -> ares_capture::Capture& {
  auto& context = captureContext;
  while(context.processor.active() && !context.processor.ready()) {
    context.processorFile.service(context.processor);
    std::this_thread::yield();
  }
  return context.processor;
}

auto failSpcCapture() -> void { captureContext.audio.fail("aram-generation-overflow"); }

auto recordSpcInstruction(const SMP::InstructionTrace& trace) -> void {
  auto& context = captureContext;
  while(context.audio.active() && !context.audio.ready()) {
    context.audioFile.service(context.audio);
    std::this_thread::yield();
  }
  context.audio.spcInstruction(trace.pc, trace.cycle, trace.state.data(), trace.count,
    trace.bytes.data(), trace.origins.data(), trace.generations.data());
}

auto failCx4Capture() -> void { captureContext.processor.fail("cx4-generation-overflow"); }

auto recordCx4Instruction(u32 pc, u16 opcode, u8 page, u32 fillBase, u16 p, u8 flags,
    const HitachiDSP::CacheByte* bytes) -> void {
  u32 origins[] = {bytes[0].origin, bytes[1].origin};
  u32 generations[] = {bytes[0].generation, bytes[1].generation};
  readyCartridgeCapture().cx4Instruction(pc, cpu.captureClock, opcode, page, fillBase, p, flags, origins, generations);
}

auto recordSuperFxInstruction(u32 pc, u64 cycle, u16 sfr, u8 source, u8 dest) -> void {
  const auto& trace = superfx.captureTrace;
  readyCartridgeCapture().gsuInstruction(pc, cycle, sfr, source, dest, trace.count, trace.bytes.data(), trace.origins.data());
}

auto recordSa1Instruction(const SA1::Trace& trace) -> void {
  auto& capture = readyCartridgeCapture();
  if(!trace.count || trace.count > trace.bytes.size()) { capture.fail("sa1-fetch-bound"); return; }
  capture.begin(trace.pc, trace.registers, trace.cycle);
  capture.mapping = trace.mapping;
  for(unsigned i = 0; i < trace.count; ++i) capture.fetchMapped(trace.bytes[i], trace.origins[i]);
  capture.end();
}

auto captureAsset(AssetEvent kind, u32 a, u32 b, u32 c, u32 d) -> void {
  auto& capture = nall::GDB::server.capture;
  std::array<u8, 33> row{};
  auto put = [&](unsigned at, u64 value, unsigned size) {
    for(unsigned i : range(size)) row[at+i] = value >> (8*i);
  };
  put(0, cpu.captureClock, 8); put(8, capture.instructionCount(), 8);
  row[16] = u8(kind);
  put(17, a, 4); put(21, b, 4); put(25, c, 4); put(29, d, 4);
  ++captureContext.assetRows;
  captureContext.assets.write(reinterpret_cast<const char*>(row.data()), row.size());
  if(!captureContext.assets) capture.fail("device-assets-write");
}

// ARM addresses need all 32 bits. Preserve the original 24-bit DSP-1 row layout.
static auto captureMailbox(u32 pc, u32 address, u8 value, u8 status, u8 flags) -> void {
  auto& capture = nall::GDB::server.capture;
  std::array<u8, 27> row{};
  u32 width = armdsp.tracePorts ? 4 : 3;
  auto put = [&](u32 offset, u64 word, u32 bytes) {
    for(u32 i : range(bytes)) row[offset+i] = word >> (8*i);
  };
  put(0, cpu.captureClock, 8);
  put(8, capture.instructionCount(), 8);
  put(16, pc, width);
  put(16 + width, address, width);
  u32 tail = 16 + width * 2;
  row[tail] = value; row[tail+1] = status; row[tail+2] = flags;
  ++captureContext.dspRows;
  captureContext.dspPorts.write(reinterpret_cast<char*>(row.data()), tail+3);
  if(!captureContext.dspPorts) capture.fail("cartridge-ports-write");
}

auto captureCpuMailbox(u32 address, u8 value, u8 status, bool statusPort, bool write, bool cpuAccess) -> void {
  auto& capture = nall::GDB::server.capture;
  bool owned = cpuAccess && capture.pendingInstruction();
  captureMailbox(owned ? capture.instructionPC() : 0, address, value, status, statusPort | write << 1 | owned << 2);
}

// Device transfers share the S-CPU clock and ordinal but never claim its instruction as their owner.
auto captureArmMailbox(u32 pc, u32 address, u8 value, u8 status, bool write) -> void {
  captureMailbox(pc, address, value, status, 8 | write << 1);
}
auto captureCheckerInput(u32 address, u8 value) -> u8 { return captureContext.checkerInput(address, value); }

auto captureControllerInput(u8 port, u8 value) -> u8 { return captureContext.input(port, value); }
