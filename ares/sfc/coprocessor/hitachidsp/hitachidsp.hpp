struct HitachiDSP : HG51B, Thread {
  Node::Object node;
  ReadableMemory rom;
  WritableMemory ram;

  struct Debugger {
    //debugger.cpp
    auto load(Node::Object) -> void;
    auto instruction() -> void;

    struct Memory {
      Node::Debugger::Memory rom;
      Node::Debugger::Memory ram;
    } memory;

    struct Tracer {
      Node::Debugger::Tracer::Instruction instruction;  //todo: HG51B needs to notify HitachiDSP when instructiosn are executed
    } tracer;
  } debugger;

  //hitachidsp.cpp
  auto load(Node::Object) -> void;
  auto unload() -> void;

  auto step(u32 clocks) -> void override;
  auto halt() -> void override;

  // Capture-local fill identity. Pre-existing and restored pages have no observed ROM origins.
  struct CacheByte { u32 origin = UINT32_MAX, generation = 0; };
  struct CacheTrace {
    std::array<std::array<CacheByte, 512>, 2> bytes{};
    u64 fillEpoch = 0;
    u32 generation = 0;
  } cacheTrace;
  auto cacheFillStarted() -> void override;
  auto readCacheByte(n24 address, n1 page, n9 offset) -> n8 override;
  auto dispatchCacheWord(n16 opcode) -> void override;
  auto power() -> void;

  auto isROM(n24 address) -> bool override;
  auto isRAM(n24 address) -> bool override;

  //HG51B read/write
  auto read(n24 address) -> n8 override;
  auto write(n24 address, n8 data) -> void override;

  //CPU ROM read/write
  auto addressROM(n24 address) const -> maybe<n24>;
  auto readROM(n24 address, n8 data = 0) -> n8;
  auto writeROM(n24 address, n8 data) -> void;

  //CPU RAM read/write
  auto addressRAM(n24 address) const -> maybe<n24>;
  auto readRAM(n24 address, n8 data = 0) -> n8;
  auto writeRAM(n24 address, n8 data) -> void;

  //HG51B data RAM read/write
  auto addressDRAM(n24 address) const -> maybe<n24>;
  auto readDRAM(n24 address, n8 data = 0) -> n8;
  auto writeDRAM(n24 address, n8 data) -> void;

  //CPU IO read/write
  auto addressIO(n24 address) const -> maybe<n24>;
  auto readIO(n24 address, n8 data = 0) -> n8;
  auto writeIO(n24 address, n8 data) -> void;

  auto firmware() const -> std::vector<n8>;
  auto serialize(serializer&) -> void;

  n32 Frequency;
  n32 Roms;
  n1  Mapping;
};

extern HitachiDSP hitachidsp;
extern u64 cartridgeCaptureEpoch;
auto failCx4Capture() -> void;
auto recordCx4Instruction(u32 pc, u16 opcode, u8 page, u32 fillBase, u16 p, u8 flags,
  const HitachiDSP::CacheByte* bytes) -> void;
