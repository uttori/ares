inline auto SMP::readRAM(n16 address, bool latch) -> n8 {
  if(latch && upload && trace.epoch == captureEpoch) {
    trace.read = {};
    if(address >= 0xffc0 && io.iplromEnable) trace.read.origin = 0x01000000 | (address & 63);
    else if(!io.ramDisable && (address & 0xfff0) != 0xf0) {
      trace.read = upload->aram[address];
      if(trace.read.origin == UINT32_MAX) trace.read.origin = 0x80000000 | address;
    }
  }
  if(address >= 0xffc0 && io.iplromEnable) return iplrom[address & 0x3f];
  if(io.ramDisable) return 0x5a;  //0xff on mini-SNES
  return dsp.apuram[address];
}

inline auto SMP::writeRAM(n16 address, n8 data) -> void {
  //writes to $ffc0-$ffff always go to apuram, even if the iplrom is enabled
  if(io.ramWritable && !io.ramDisable) {
    u32 origin = UINT32_MAX;
    if(upload && trace.epoch == captureEpoch && trace.count) {
      auto op = trace.bytes[0];
      if(op == 0xd7 || op == 0xc4 || op == 0xc5) origin = upload->accumulator;
    }
    traceRamWrite(address, origin);
    dsp.apuram[address] = data;
  }
}

auto SMP::idle() -> void {
  if(r.wait || r.stop) finishTrace();
  wait(0);
}

auto SMP::read(n16 address) -> n8 {
  if((address & 0xfffc) == 0x00f4) {
    //reads from $00f4-$00f7 require more time than internal reads
    wait(1, address);
    n8 data = readRAM(address, true);
    if((address & 0xfff0) == 0x00f0) data = readIO(address);
    // readIO has synchronized the sender. Latch the exact port generation before the trailing wait.
    if(upload && trace.epoch == captureEpoch && trace.count == 2 && trace.bytes[0] == 0xe4)
      upload->accumulator = upload->ports[address & 3];
    wait(1, address);
    return data;
  } else {
    wait(0, address);
    n8 data = readRAM(address, true);
    if((address & 0xfff0) == 0x00f0) data = readIO(address);
    return data;
  }
}

auto SMP::write(n16 address, n8 data) -> void {
  wait(0, address);
  writeRAM(address, data);  //even IO writes affect underlying RAM
  if((address & 0xfff0) == 0x00f0) writeIO(address, data);
}

auto SMP::readDisassembler(n16 address) -> n8 {
  if((address & 0xfff0) == 0x00f0) return 0x00;
  return readRAM(address);
}
