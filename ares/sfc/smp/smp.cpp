#include <sfc/sfc.hpp>

namespace ares::SuperFamicom {

SMP smp;
#include "memory.cpp"
#include "io.cpp"
#include "timing.cpp"
#include "debugger.cpp"
#include "serialization.cpp"

auto SMP::load(Node::Object parent) -> void {
  node = parent->append<Node::Object>("SMP");

  debugger.load(node);
}

auto SMP::unload() -> void {
  debugger = {};
  node = {};
}

auto SMP::main() -> void {
  if(r.wait) return instructionWait();
  if(r.stop) return instructionStop();

  trace.epoch = captureEpoch;
  if(trace.epoch) {
    trace.pc = r.pc.w;
    trace.cycle = cpu.captureClock;
    trace.count = 0;
    trace.state = {u8(r.ya.byte.l), u8(r.x), u8(r.ya.byte.h), u8(r.s), u8(r.p), u8(io.iplromEnable)};
  }
  debugger.instruction();
  instruction();
  finishTrace();
}

// Fetch callbacks consume the value latched at the bus read, even if a subsequent wait yielded to the CPU.
auto SMP::instructionFetch(n8 value) -> void {
  if(!upload || trace.epoch != captureEpoch) return;
  if(trace.count < trace.bytes.size()) {
    trace.bytes[trace.count] = value;
    trace.origins[trace.count] = trace.read.origin;
    trace.generations[trace.count] = trace.read.generation;
  }
  if(trace.count++ == 0) {
    // The IPL acknowledges the index with MOV dp,Y between MOV A,port and MOV [dp]+Y,A.
    // Preserve A only through these known stores. Other instructions must prove a new origin.
    if(value != 0xcb && value != 0xd7 && value != 0xc4 && value != 0xc5) upload->accumulator = UINT32_MAX;
  }
}

auto SMP::finishTrace() -> void {
  if(upload && trace.epoch == captureEpoch) recordSpcInstruction(trace);
  trace.epoch = 0;
}

auto SMP::traceRamWrite(n16 address, u32 origin) -> void {
  if(!upload) return;
  auto& backing = upload->aram[address];
  if(backing.generation == UINT32_MAX) { failSpcCapture(); return; }
  ++backing.generation;
  backing.origin = origin;
}

auto SMP::finishHostLoad(bool narrow) -> void {
  // For these LDA modes the last bus reads are exactly the low/high accumulator bytes.
  // The following STA may propagate them. Arithmetic, staging through RAM, and other loaders stay unknown.
  auto& host = *upload;
  switch(host.hostOpcode) {
  case 0xad: case 0xbd: case 0xb9: case 0xaf: case 0xbf: case 0xb1: case 0xb7:
    host.hostAccumulator = host.hostReads;
    if(narrow) host.hostAccumulator = {host.hostReads[1], UINT32_MAX};
    break;
  default: host.hostAccumulator.fill(UINT32_MAX);
  }
}

auto SMP::power(bool reset) -> void {
  if(auto fp = system.pak->read("ipl.rom")) {
    fp->read(iplrom, 64);
  }

  trace = {}; captureEpoch = 0; upload.reset();
  SPC700::power();
  create(system.apuFrequency() / 12.0, std::bind_front(&SMP::main, this));

  r.pc.byte.l = iplrom[62];
  r.pc.byte.h = iplrom[63];

  io = {};
  timer0 = {};
  timer1 = {};
  timer2 = {};
}

}
