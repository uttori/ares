struct NECDSP : uPD96050, Thread {
  Node::Object node;
  // Debugger-only latches associate the resolved device port with the enclosing CPU/DMA transfer.
  string dsp1Firmware;
  bool tracePorts = false, portObserved = false, statusPort = false;
  u8 portStatus = 0;
  n32 Frequency = 0;

  struct Debugger {
    //debugger.cpp
    auto load(Node::Object) -> void;
    auto instruction() -> void;

    struct Tracer {
      Node::Debugger::Tracer::Instruction instruction;
    } tracer;
  } debugger;

  //necdsp.cpp
  auto load(Node::Object) -> void;
  auto unload() -> void;

  auto main() -> void;
  auto power() -> void;

  //memory.cpp
  auto read(n24 address, n8 data) -> n8;
  auto write(n24 address, n8 data) -> void;

  auto readRAM(n24 address, n8 data) -> n8;
  auto writeRAM(n24 address, n8 data) -> void;

  auto firmware() const -> std::vector<n8>;

  //serialization.cpp
  auto serialize(serializer&) -> void;
};

extern NECDSP necdsp;
