import createAres from './ares.mjs';

/**
 * Ares returns byte offsets into its growing linear memory. Stream pointers are borrowed until the next step.
 * @typedef {{HEAPU8: Uint8Array, _malloc: (bytes: number) => number, _free: (ptr: number) => void,
 *   _boot: (ptr: number, size: number) => number, _step: () => void, _frames: () => number,
 *   _width: () => number, _height: () => number, _pixels: () => number, _refresh_hz: () => number,
 *   _samples: () => number, _sample_count: () => number, _sound: (on: number) => void,
 *   _buttons: (mask: number) => void, _sram: () => number, _sram_size: () => number, _switch_count: () => number}} Ares
 */

/**
 * Each worker owns one powered cartridge until the player closes or rebuilds.
 * @param {MessageEvent<{rom: ArrayBuffer, save?: Uint8Array}>} event Owned ROM and optional saved battery RAM.
 */
self.onmessage = async ({data}) => {
  try {
    const rom = data.rom;
    if (!(rom instanceof ArrayBuffer) || !rom.byteLength || rom.byteLength > 0x400200) throw new Error('Choose a LoROM or HiROM cartridge up to 4 MiB.');
    const core = /** @type {Ares} */ (await createAres());
    const pointer = core._malloc(rom.byteLength);
    if (!pointer) throw new Error('Could not allocate cartridge memory.');
    core.HEAPU8.set(new Uint8Array(rom), pointer);
    const ready = core._boot(pointer, rom.byteLength);
    core._free(pointer); // boot copies the image into the ares cartridge pak.
    if (!ready) throw new Error('Unsupported header or cartridge hardware. This player supports standard LoROM and HiROM.');
    const size = core._sram_size(), offset = core._sram();
    if (size && data.save?.length === size) core.HEAPU8.set(data.save, offset);
    const saved = core.HEAPU8.slice(offset, offset + size);
    self.onmessage = (/** @type {MessageEvent<{buttons?: number, sound?: boolean}>} */ {data: controls}) => {
      if (typeof controls.buttons === 'number') core._buttons(controls.buttons);
      if (typeof controls.sound === 'boolean') core._sound(Number(controls.sound));
    };
    self.postMessage({ready: true, battery: size});
    let elapsed = 0, samples = 0;
    const frameMs = 1000 / core._refresh_hz();
    let deadline = performance.now();
    function frame() {
      try {
        const start = performance.now();
        const before = core._switch_count();
        core._step();
        const count = core._frames();
        const duration = performance.now() - start;
        const width = core._width(), height = core._height();
        if (width && height) {
          // Transfer copies so the next step can reuse Wasm memory for both pixels and sound.
          const startPixel = core._pixels();
          const pixels = core.HEAPU8.slice(startPixel, startPixel + width * height * 4);
          const audio = new Float32Array(core.HEAPU8.buffer, core._samples(), core._sample_count()).slice();
          if (count > 10) { elapsed += duration; samples++; }
          self.postMessage({count, width, height, pixels, audio, duration, heap: core.HEAPU8.byteLength,
            switches: (core._switch_count() - before) >>> 0, ms: samples ? elapsed / samples : duration}, {transfer: [pixels.buffer, audio.buffer]});
        }
        // Compare live battery RAM before yielding so closing a frame after an in-game save retains it.
        for (let i = 0; i < size; i++) {
          if (saved[i] !== core.HEAPU8[offset + i]) {
            saved.set(core.HEAPU8.subarray(offset, offset + size));
            self.postMessage({save: saved});
            break;
          }
        }
        // Carry fractional deadlines forward without accumulating catch-up frames after a suspended tab.
        const now = performance.now();
        deadline = Math.max(deadline + frameMs, now);
        setTimeout(frame, Math.max(0, deadline - now));
      } catch (error) {
        self.postMessage({error: String(error)});
      }
    }
    frame();
  } catch (error) {
    self.postMessage({error: String(error)});
  }
};
