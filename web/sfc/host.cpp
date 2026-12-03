#include <sfc/sfc.hpp>
#include <emscripten.h>
#include "firmware.hpp"

namespace {
// Nodes and borrowed frame buffers belong to one worker for its entire lifetime.
struct Browser : ares::Platform {
  ares::Node::System root;
  ares::VFS::Pak system = std::make_shared<vfs::directory>();
  ares::VFS::Pak cartridge = std::make_shared<vfs::directory>();
  std::vector<uint32_t> rgba;
  ares::Node::Input::Button pad[12];
  std::vector<float> stereo48k;
  bool sound = false, battery = false;
  double rate = 60.0;
  void refreshRateHint(double hz) override { if (hz > 0) rate = hz; }
  uint32_t width = 0, height = 0, frames = 0;

  auto pak(ares::Node::Object node) -> ares::VFS::Pak override {
    if (node->is<ares::Node::System>()) return system;
    return cartridge;
  }

  void audio(ares::Node::Audio::Stream stream) override {
    // Always drain the resampler so muting the speakers preserves DSP timing.
    double stereo[2];
    while (stream->pending()) {
      stream->read(stereo);
      if (sound) stereo48k.insert(stereo48k.end(), stereo, stereo + 2);
    }
  }

  void video(ares::Node::Video::Screen screen, const u32* data, u32 pitch, u32 w, u32 h) override {
    width = screen->width() * screen->scaleX();
    height = screen->height() * screen->scaleY();
    if (!width || !height) return;
    rgba.resize(width * height);
    // ares supplies pitched ARGB words. ImageData reads tightly packed RGBA bytes.
    for (uint32_t y = 0; y < height; ++y) {
      const auto* row = data + (y * h / height) * (pitch / sizeof(uint32_t));
      for (uint32_t x = 0; x < width; ++x) {
        uint32_t c = row[x * w / width];
        rgba[y * width + x] = 0xff000000 | ((c & 0xff) << 16) | (c & 0xff00) | ((c >> 16) & 0xff);
      }
    }
    ++frames;
  }
} browser;
}

extern "C" {
// One module per cartridge keeps rebuilds independent. The browser discards the worker on exit.
EMSCRIPTEN_KEEPALIVE int boot(const uint8_t* rom, unsigned size) {
  if (!rom || browser.root || size > 0x400200) return 0;
  // A copier header precedes the mapped image and shifts both internal header offsets.
  if (size % 32768 == 512) { rom += 512; size -= 512; }
  if (!size || size % 32768) return 0;
  const uint8_t* header = nullptr;
  int best = -1;
  bool hirom = false;
  for (unsigned bank = 0; bank < 2; ++bank) {
    unsigned end = 32768 << bank;
    if (size < end) continue;
    auto h = rom + end - 64;
    if ((h[0x15] & 0xef) != 0x20 + bank || !(h[0x3d] & 0x80)) continue;
    // Homebrew can omit its checksum. A valid complement breaks ties between plausible headers.
    int score = ((h[0x1c] ^ h[0x1e]) == 255 && (h[0x1d] ^ h[0x1f]) == 255) ? 1 : 0;
    if (score > best) { header = h; best = score; hirom = bank == 1; }
  }
  if (!header || header[0x16] > 2 || header[0x18] > 9) return 0;
  unsigned ram = header[0x18] ? 1024u << header[0x18] : 0;
  browser.battery = ram && header[0x16] == 2;
  string board = hirom ? "HIROM" : "LOROM";
  if (ram) {
    board.append("-RAM");
    if (!hirom && size <= 0x200000) board.append("#A");
    browser.cartridge->append("save.ram", ram);
    // Match mia's erased-cartridge contents before applying any browser battery save.
    auto file = browser.cartridge->write("save.ram");
    std::fill_n(file->data(), ram, 0xff);
  }
  auto region = header[0x19];
  bool ntsc = region <= 1 || region == 0x0b || region == 0x0d || region == 0x0f || region == 0x10;
  ares::platform = &browser;
  browser.system->append("ipl.rom", std::span{Firmware::IPL});
  browser.system->append("boards.bml", std::span{Firmware::Boards});
  browser.cartridge->setAttribute("board", board);
  browser.cartridge->setAttribute("region", ntsc ? "NTSC" : "PAL");
  browser.cartridge->append("program.rom", std::span{rom, size});
  // Selecting the PPU installs its implementation before bus reset maps the registers.
  ares::SuperFamicom::option("Pixel Accuracy", "false");
  if (!ares::SuperFamicom::load(browser.root, ntsc ? "[Nintendo] Super Famicom (NTSC)" : "[Nintendo] Super Famicom (PAL)")) return 0;
  auto slot = browser.root->find<ares::Node::Port>("Cartridge Slot");
  if (!slot) return 0;
  slot->allocate();
  slot->connect();
  auto port = browser.root->find<ares::Node::Port>("Controller Port 1");
  if (!port) return 0;
  auto gamepad = port->allocate("Gamepad");
  if (!gamepad) return 0;
  port->connect();
  // Cache the SNES serial bit order once. Controller polling reads the node values directly.
  const char* names[] = {"B", "Y", "Select", "Start", "Up", "Down", "Left", "Right", "A", "X", "L", "R"};
  for (unsigned i = 0; i < 12; ++i) browser.pad[i] = gamepad->find<ares::Node::Input::Button>(names[i]);
  browser.root->power();
  return 1;
}

// Asyncify resumes step through a trampoline. Read results after control has returned to JS.
EMSCRIPTEN_KEEPALIVE void step() {
  browser.stereo48k.clear();
  browser.root->run();
}
// Bits 0..11 follow the SNES serial order cached during boot.
EMSCRIPTEN_KEEPALIVE void buttons(unsigned mask) {
  for (unsigned i = 0; i < 12; ++i) browser.pad[i]->setValue((mask >> i) & 1);
}
EMSCRIPTEN_KEEPALIVE void sound(int enabled) { browser.sound = enabled; }
// JS copies these borrowed samples and pixels before stepping the machine again.
EMSCRIPTEN_KEEPALIVE const float* samples() { return browser.stereo48k.data(); }
EMSCRIPTEN_KEEPALIVE unsigned sample_count() { return browser.stereo48k.size(); }
EMSCRIPTEN_KEEPALIVE void* sram() { return ares::SuperFamicom::cartridge.ram.data(); }
EMSCRIPTEN_KEEPALIVE unsigned sram_size() {
  return browser.battery ? unsigned(ares::SuperFamicom::cartridge.ram.size()) : 0;
}
EMSCRIPTEN_KEEPALIVE double refresh_hz() { return browser.rate; }
EMSCRIPTEN_KEEPALIVE unsigned frames() { return browser.frames; }
EMSCRIPTEN_KEEPALIVE const uint32_t* pixels() { return browser.rgba.data(); }
EMSCRIPTEN_KEEPALIVE unsigned width() { return browser.width; }
EMSCRIPTEN_KEEPALIVE unsigned height() { return browser.height; }
}
