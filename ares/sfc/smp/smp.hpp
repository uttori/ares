//Sony CXP1100Q-1

struct SMP : SPC700, Thread {
  Node::Object node;

  struct Debugger {
    //debugger.cpp
    auto load(Node::Object) -> void;
    auto instruction() -> void;

    struct Tracer {
      Node::Debugger::Tracer::Instruction instruction;
    } tracer;
  } debugger;

  auto synchronizing() const -> bool override { return scheduler.synchronizing(); }

  //smp.cpp
  auto load(Node::Object) -> void;
  auto unload() -> void;

  auto main() -> void;
  auto power(bool reset) -> void;

  //io.cpp
  auto portRead(n2 port) const -> n8;
  auto portWrite(n2 port, n8 data) -> void;

  //serialization.cpp
  auto serialize(serializer&) -> void;

  n8 iplrom[64];

  // Capture-only shadow memory. A fresh session has no evidence about pre-existing ARAM.
  struct Backing { u32 origin = UINT32_MAX, generation = 0; };
  struct UploadTrace {
    std::array<Backing, 65536> aram{};
    std::array<u32, 4> ports{UINT32_MAX, UINT32_MAX, UINT32_MAX, UINT32_MAX};
    u32 accumulator = UINT32_MAX, hostWrite = UINT32_MAX;
    std::array<u32, 2> hostReads{}, hostAccumulator{UINT32_MAX, UINT32_MAX};
    u32 hostFetches = 0, hostWrites = 0;
    u8 hostOpcode = 0;
    // These latches exist only during this recording; pre-capture pipeline state has unknown provenance.
    u8 decompressed = 0;
    u32 dirSource = UINT32_MAX, pointerEntry = UINT32_MAX, pointerSource = UINT32_MAX;
    bool directorySeen = false, pointerSeen = false;
    std::array<bool, 8> keyedVoices{};
  };
  std::unique_ptr<UploadTrace> upload;
  u64 captureEpoch = 0;
  struct InstructionTrace {
    u64 epoch = 0, cycle = 0;
    u16 pc = 0;
    unsigned count = 0;
    std::array<u8, 6> state{};
    std::array<u8, 3> bytes{};
    std::array<u32, 3> origins{}, generations{};
    Backing read;
  } trace;
  auto instructionFetch(n8 value) -> void override;
  auto finishTrace() -> void;
  auto traceRamWrite(n16 address, u32 origin = UINT32_MAX) -> void;
  auto finishHostLoad(bool narrow) -> void;


private:
  struct IO {
    //timing
    u32 clockCounter = 0;
    u32 dspCounter = 0;

    //external
    n8 apu0;
    n8 apu1;
    n8 apu2;
    n8 apu3;

    //$00f0
    n1 timersDisable;
    n1 ramWritable = true;
    n1 ramDisable;
    n1 timersEnable = true;
    n2 externalWaitStates;
    n2 internalWaitStates;

    //$00f1
    n1 iplromEnable = true;

    //$00f2
    n8 dspAddress;

    //$00f4-00f7
    n8 cpu0;
    n8 cpu1;
    n8 cpu2;
    n8 cpu3;

    //$00f8-00f9
    n8 aux4;
    n8 aux5;
  } io;

  //memory.cpp
  auto readRAM(n16 address, bool latch = false) -> n8;
  auto writeRAM(n16 address, n8 data) -> void;

  auto idle() -> void override;
  auto read(n16 address) -> n8 override;
  auto write(n16 address, n8 data) -> void override;

  auto readDisassembler(n16 address) -> n8 override;

  //io.cpp
  auto readIO(n16 address) -> n8;
  auto writeIO(n16 address, n8 data) -> void;

  template<u32 Frequency>
  struct Timer {
    n8 stage0;
    n8 stage1;
    n8 stage2;
    n4 stage3;
    b1 line;
    b1 enable;
    n8 target;

    //timing.cpp
    auto step(u32 clocks) -> void;
    auto synchronizeStage1() -> void;

    //serialization.cpp
    auto serialize(serializer&) -> void;
  };

  Timer<128> timer0;
  Timer<128> timer1;
  Timer< 16> timer2;

  //timing.cpp
  auto wait(bool halve, maybe<n16> address = nothing) -> void;
  auto step(u32 clocks) -> void;
  auto stepTimers(u32 clocks) -> void;
};

extern SMP smp;
auto recordSpcInstruction(const SMP::InstructionTrace& trace) -> void;
auto failSpcCapture() -> void;
