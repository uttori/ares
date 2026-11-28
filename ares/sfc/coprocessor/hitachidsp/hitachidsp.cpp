HitachiDSP hitachidsp;
#include "memory.cpp"
#include "debugger.cpp"
#include "serialization.cpp"

auto HitachiDSP::load(Node::Object parent) -> void {
  node = parent->append<Node::Object>("Hitachi");

  debugger.load(node);
}

auto HitachiDSP::unload() -> void {
  node = {};
  debugger = {};

  rom.reset();
  ram.reset();
  std::erase(cpu.coprocessors, this);
  Thread::destroy();
}

auto HitachiDSP::step(u32 clocks) -> void {
  HG51B::step(clocks);
  Thread::step(clocks);
  Thread::synchronize(cpu);
}

auto HitachiDSP::halt() -> void {
  HG51B::halt();
  if(io.irq == 0) cpu.irq(r.i = 1);
}

auto HitachiDSP::cacheFillStarted() -> void {
  cacheTrace.fillEpoch = cartridgeCaptureEpoch;
  if(!cartridgeCaptureEpoch) return;
  if(cacheTrace.generation == UINT32_MAX) return failCx4Capture();
  ++cacheTrace.generation;
}

auto HitachiDSP::readCacheByte(n24 address, n1 page, n9 offset) -> n8 {
  auto data = read(address);
  if(cartridgeCaptureEpoch && cacheTrace.fillEpoch == cartridgeCaptureEpoch) {
    // Only the cartridge ROM bus yields a physical file offset. RAM and device reads stay unbacked.
    u32 origin = UINT32_MAX;
    if(auto linear = addressROM(address); linear && rom.size()) origin = bus.mirror(*linear, rom.size());
    cacheTrace.bytes[page][offset] = {origin, cacheTrace.generation};
  }
  return data;
}

auto HitachiDSP::dispatchCacheWord(n16 opcode) -> void {
  if(!cartridgeCaptureEpoch) return;
  u8 flags = r.n << 4 | r.z << 3 | r.c << 2 | r.v << 1 | r.i;
  recordCx4Instruction(r.pb << 8 | r.pc, opcode, io.cache.page, io.cache.address[io.cache.page],
    r.p, flags, cacheTrace.bytes[io.cache.page].data() + 2 * r.pc);
}

auto HitachiDSP::power() -> void {
  HG51B::power();
  Thread::create(Frequency, [&] { main(); });
  cpu.coprocessors.push_back(this);
}
