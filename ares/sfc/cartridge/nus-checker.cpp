// Checker board registers and separate scratch/list RAM. The optional shared image
// lets a halted research session supply external test-unit responses at the bus boundary.
struct NusChecker {
  static constexpr unsigned Control = 0x100;
  static constexpr unsigned Scratch = Control;
  static constexpr unsigned Log = Scratch + 0x800;
  static constexpr unsigned Output = Log + 0x40000;
  static constexpr unsigned SecondarySave = Output + 0x20;
  static constexpr unsigned FullSheets = SecondarySave + 0x1000;
  static constexpr unsigned Eeprom = FullSheets + 0x20000;
  static constexpr unsigned EepromReceipt = Eeprom + 0x1000;
  static constexpr unsigned Size = EepromReceipt + 8;
  unsigned char* bytes = nullptr;
  unsigned char copyCommand = 0;
  unsigned copyWaitReads = 0;
  bool pending = false;
  bool strobed = false;

  std::vector<u8> memory;
  nall::file_map fixture;
  std::vector<string> previousDevices;

  auto connect() -> void {
    if(const char* path = std::getenv("UTTORI_CHECKER_BOARD")) {
      if(file::size(path) != Size || !fixture.open(path, nall::file_map::mode::modify) || fixture.size() != Size || !fixture.data()) {
        std::fputs("Invalid Checker board backing file.\n", stderr);
        std::exit(2);
      }
      bytes = fixture.data();
    } else {
      memory.assign(Size, 0);
      bytes = memory.data();
      bytes[0] = 0xf0; // No cassette inserted.
      bytes[1] = 0x80; // Test-unit power ready.
      bytes[3] = 1;
      bytes[4] = 0x55;
      bytes[5] = 0xaa; // Little-endian startup acknowledgement at $67E4.
      std::fill_n(bytes + 0x10, 16, 0xff);
      std::fill_n(bytes + 0x20, 32, 0x20);
      bytes[13] = 1; // Enable the EEPROM command engine.
    }
    // Saved gamepad preferences must not displace the panel when the frontend reconnects ports.
    previousDevices = controllerPort1.port->supported();
    controllerPort1.port->setSupported({"NUS Checker Panel"});
    auto read = std::bind_front(&NusChecker::readBus, this);
    auto write = std::bind_front(&NusChecker::writeBus, this);
    bus.map(read, write, "00:21b0-21b3,21c0-21cf,6000-67ff");
    bus.map(read, write, "40-47:0000-7fff");
    // Optional fixtures can replace the normal save mirror and delay one SPC-ready observation.
    if(fixture) {
      bus.map(read, write, "70-73:0000-7fff");
      bus.map(read, std::bind_front(&CPU::writeAPU, &cpu), "00:2140");
    }
  }

  auto power() -> void {
    std::fill_n(bytes + Output, 0x20, 0);
    copyCommand = copyWaitReads = 0;
    pending = strobed = false;
  }

  auto disconnect() -> void {
    controllerPort1.port->setSupported(previousDevices);
    bytes = nullptr;
    fixture.close();
    std::vector<u8>().swap(memory);
  }

  auto serialize(serializer& s) -> void {
    s(std::span<u8>{bytes, Size});
    s(copyCommand); s(copyWaitReads); s(pending); s(strobed);
  }

  auto readBus(n24 address, n8 data) -> n8 {
    n8 value = readMapped(address, data);
    // Board RAM is deterministic until a research fixture drives it between instructions.
    if(fixture || address == 0x21c2 || address == 0x21c6) return captureCheckerInput(address, value);
    return value;
  }

  auto readMapped(n24 address, n8 data) -> n8 {
    if(auto result = read(address)) return *result;
    if(address == 0x2140) return cpu.readAPU(address, data);
    if(address >= 0x700000 && cartridge.ram.size()) return cartridge.ram.read((address & 0x7fff) % cartridge.ram.size());
    return data;
  }

  auto writeBus(n24 address, n8 data) -> void {
    if(write(address, data)) return;
    if(address >= 0x700000 && cartridge.ram.size()) cartridge.ram.write((address & 0x7fff) % cartridge.ram.size(), data);
  }

  // Bank $00 scratch and banks $40–$47 log are independent of the cartridge save at $70.
  unsigned memoryOffset(unsigned address) const {
    if(address >= 0x6000 && address < 0x6800) return Scratch + (address - 0x6000);
    if(bytes[12] && address >= 0x700000 && address < 0x740000 && !(address & 0x8000)) {
      return FullSheets + ((address - 0x700000) >> 16) * 0x8000 + (address & 0x7fff);
    }
    // The experiment can separate the secondary save from ares's default cartridge mirror.
    if(bytes[8] && address >= 0x720000 && address < 0x721000) return SecondarySave + (address - 0x720000);
    if(address >= 0x400000 && address < 0x480000 && !(address & 0x8000)) {
      return Log + ((address - 0x400000) >> 16) * 0x8000 + (address & 0x7fff);
    }
    return 0;
  }

  // The ROM exposes a command and completion poll. EEPROM contents and readback live inside this fixture.
  unsigned char pollEepromCopy() {
    auto* result = bytes + EepromReceipt;
    if (!copyCommand || !result[2]) return bytes[2];
    if (result[2] == 1 && ++result[3] == 3) {
      unsigned length = result[1] ? 0x800 : 0x200;
      auto* cassette = bytes + Eeprom;
      auto* checker = cassette + 0x800;
      auto* input = copyCommand == 0x20 ? cassette : checker;
      auto* output = copyCommand == 0x20 ? checker : cassette;
      for (unsigned i = 0; i < length; ++i) output[i] = input[i];
      // A controlled readback fault exercises the stock wait without inventing an error reply.
      if (bytes[13] == 2) output[0x15] ^= 1;
      unsigned matched = 0;
      for (unsigned i = 0; i < length; ++i) matched += output[i] == input[i];
      result[4] = matched & 0xff;
      result[5] = matched >> 8;
      result[2] = matched == length ? 2 : 3;
    }
    if (result[2] != 2) return 0;
    // Extra busy reads give the PPU time to present the executing message. Their count is a test input.
    if (copyWaitReads) {
      --copyWaitReads;
      return 0;
    }
    return 0xf0;
  }

  std::optional<unsigned char> read(unsigned address) {
    auto* panel = dynamic_cast<CheckerPanel*>(controllerPort1.device.get());
    switch(address) {
    case 0x2140:
      // One CPU-side observation can miss the SPC boot-ready byte while the SPC keeps running.
      if(bytes[11]) {
        --bytes[11];
        return 0;
      }
      return {};
    case 0x21b3: return bytes[13] ? pollEepromCopy() : bytes[2];
    case 0x21c1:
      // The last channel's fixture sample becomes visible after the CPU pulses the latch.
      if(strobed) {
        pending = false;
        strobed = false;
        bytes[Output + 1] = bytes[0x20 + (bytes[Output] & 31)];
      }
      return bytes[Output + 1];
    case 0x21c2: {
      u8 status = bytes[0] & 0xfe;
      if(panel && panel->pressed(panel->insert)) status &= 0x0f;
      return status | (pending && bytes[3] != 0);
    }
    case 0x21c3: case 0x21c4: return bytes[Output + address - 0x21c0];
    case 0x21c5:
      // The fixture can drive selected read bits without changing the CPU's output latch.
      return (bytes[Output + 5] & ~bytes[9]) | (bytes[10] & bytes[9]);
    case 0x21c6: {
      u8 row = bytes[Output + 6] & 15;
      u8 columns = bytes[0x10 + row];
      if(panel) columns &= panel->readRow(row);
      return columns;
    }
    case 0x21cb: return (bytes[1] & 0x80) | (bytes[Output + 11] & 0x7f);
    // The test unit drives these reply bytes separately from the guest's scratch writes.
    case 0x67e4: return bytes[4];
    case 0x67e5: return bytes[5];
    case 0x67eb: return bytes[6];
    case 0x67ec: return bytes[7];
    default:
      if(auto offset = memoryOffset(address)) return bytes[offset];
      return {};
    }
  }

  bool write(unsigned address, unsigned char value) {
    if (bytes[13] && address == 0x21b0) {
      copyCommand = value;
      return true;
    }
    if (bytes[13] && address == 0x21b1) {
      if ((copyCommand == 0x20 || copyCommand == 0x30) &&
          (value == 0 || value == 0x80) && (bytes[Output + 4] & 0x84) == 0x84) {
        auto* result = bytes + EepromReceipt;
        result[0] = copyCommand;
        result[1] = value;
        result[2] = 1;
        result[3] = result[4] = result[5] = 0;
        copyWaitReads = bytes[14] | (bytes[15] << 8);
      }
      return true;
    }
    if(address >= 0x21c0 && address <= 0x21cf) {
      const auto offset = address - 0x21c0;
      // $21C1 is a strobe on writes and a sample latch on reads.
      if(offset == 1) {
        if(value & 0x80) strobed = pending;
        return true;
      }
      bytes[Output + offset] = value;
      if(offset == 0) {
        pending = true;
        strobed = false;
      }
      return true;
    }
    if(auto offset = memoryOffset(address)) {
      bytes[offset] = value;
      return true;
    }
    return false;
  }
};

static NusChecker checker{};
