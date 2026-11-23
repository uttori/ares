auto SuperFX::read(n24 address, n8 data) -> n8 {
  return readMapped(address, data, nullptr);
}

auto SuperFX::readMapped(n24 address, n8 data, u32* origin) -> n8 {
  if(origin) *origin = CaptureTrace::unknown;
  if((address & 0xc00000) == 0x000000) {  //$00-3f:0000-7fff,:8000-ffff
    while(!regs.scmr.ron) {
      step(6);
      synchronize(cpu);
      if(scheduler.synchronizing()) break;
    }
    u32 offset = (((address & 0x3f0000) >> 1) | (address & 0x7fff)) & romMask;
    if(origin && offset < rom.size()) *origin = offset;
    return rom.read(offset);
  }

  if((address & 0xe00000) == 0x400000) {  //$40-5f:0000-ffff
    while(!regs.scmr.ron) {
      step(6);
      synchronize(cpu);
      if(scheduler.synchronizing()) break;
    }
    u32 offset = address & romMask;
    if(origin && offset < rom.size()) *origin = offset;
    return rom.read(offset);
  }

  if((address & 0xfe0000) == 0x700000) {  //$70-71:0000-ffff
    while(!regs.scmr.ran) {
      step(6);
      synchronize(cpu);
      if(scheduler.synchronizing()) break;
    }
    if(origin) *origin = 0x80000000u | (address & ramMask);
    return ram.read(address & ramMask);
  }

  return data;
}

auto SuperFX::write(n24 address, n8 data) -> void {
  if((address & 0xfe0000) == 0x700000) {  //$70-71:0000-ffff
    while(!regs.scmr.ran) {
      step(6);
      synchronize(cpu);
      if(scheduler.synchronizing()) break;
    }
    return ram.write(address & ramMask, data);
  }
}

auto SuperFX::readOpcode(n16 address) -> n8 {
  captureTrace.pipelineAddress = regs.pbr << 16 | address;
  n16 offset = address - regs.cbr;
  if(offset < 512) {
    if(cache.valid[offset >> 4] == false) {
      u32 dp = offset & 0xfff0;
      u32 sp = (regs.pbr << 16) + ((regs.cbr + dp) & 0xfff0);
      for(u32 n : range(16)) {
        step(regs.clsr ? 5 : 6);
        cache.buffer[dp] = readMapped(sp++, 0, &captureTrace.cacheOrigins[dp]);
        ++dp;
      }
      cache.valid[offset >> 4] = true;
    } else {
      step(regs.clsr ? 1 : 2);
    }
    captureTrace.pipelineOrigin = captureTrace.cacheOrigins[offset];
    return cache.buffer[offset];
  }

  if(regs.pbr <= 0x5f) {
    //$00-5f:0000-ffff ROM
    syncROMBuffer();
    step(regs.clsr ? 5 : 6);
    return readMapped(regs.pbr << 16 | address, 0, &captureTrace.pipelineOrigin);
  } else {
    //$60-7f:0000-ffff RAM
    syncRAMBuffer();
    step(regs.clsr ? 5 : 6);
    return readMapped(regs.pbr << 16 | address, 0, &captureTrace.pipelineOrigin);
  }
}

inline auto SuperFX::peekpipe() -> n8 {
  n8 result = regs.pipeline;
  regs.pipeline = readOpcode(regs.r[15]);
  regs.r[15].modified = false;
  return result;
}

inline auto SuperFX::pipe() -> n8 {
  n8 result = regs.pipeline;
  captureTrace.consume(result);
  regs.pipeline = readOpcode(++regs.r[15]);
  regs.r[15].modified = false;
  return result;
}

auto SuperFX::flushCache() -> void {
  for(u32 n : range(32)) cache.valid[n] = false;
}

auto SuperFX::readCache(n16 address) -> n8 {
  address = (address + regs.cbr) & 511;
  return cache.buffer[address];
}

auto SuperFX::writeCache(n16 address, n8 data) -> void {
  address = (address + regs.cbr) & 511;
  captureTrace.cacheOrigins[address] = CaptureTrace::unknown;
  cache.buffer[address] = data;
  if((address & 15) == 15) cache.valid[address >> 4] = true;
}
