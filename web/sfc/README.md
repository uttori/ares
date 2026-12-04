# Super Famicom in the browser

This frontend runs ares in a dedicated Web Worker. It accepts local LoROM and HiROM cartridges up to 4 MiB, including images with a 512-byte copier header. The loader supports standard ROM and RAM boards. Enhancement-chip boards require additional cartridge mapping.

## Build and run

From the repository root, build the ares resource compiler for your host. The browser build uses this tool to embed the SNES firmware and board descriptions. Follow the prerequisites for your host in the [ares build instructions](../../README.md#building-ares).

```sh
cmake -S . -B build_native
cmake --build build_native --target sourcery --config Release
```

Activate the Emscripten SDK (tested with 4.0.20) and make sure Ninja is on your path. The preset uses the SDK in `EMSDK` and the host tool in `build_native`. If you already built sourcery elsewhere, pass `-Dsourcery_DIR=/path/to/native/build` when configuring.

```sh
cmake --preset wasm-sfc
cmake --build --preset wasm-sfc
emrun --no-browser --hostname 127.0.0.1 --port 8080 build_wasm/public/index.html
```

Open [the local player](http://127.0.0.1:8080/) and choose a cartridge. Focus the canvas to use the keyboard or a standard gamepad. The Sound button enables stereo playback. The player stores battery RAM in the browser under the cartridge’s SHA-256. Each file selection starts a fresh worker.

## Use the core from another page

Serve the files from the build’s `public` directory together over HTTPS or localhost. Create a module worker from `worker.js` and transfer the assembled ROM as an `ArrayBuffer`. The buffer is transferred to the worker and becomes detached on the sending side.

```js
const worker = new Worker('./worker.js', { type: 'module' });
worker.onmessage = ({ data }) => {
  if (data.error) throw new Error(data.error);
  if (!data.pixels) return;
  if (canvas.width !== data.width || canvas.height !== data.height) {
    canvas.width = data.width;
    canvas.height = data.height;
  }
  const pixels = new Uint8ClampedArray(data.pixels.buffer);
  canvas.getContext('2d').putImageData(new ImageData(pixels, data.width, data.height), 0, 0);
};
worker.postMessage({ rom }, [rom]);
```

The worker sends `{ ready: true, battery }` when boot completes. It accepts a 12-bit controller mask in SNES serial order and a boolean sound flag. Frame messages contain RGBA pixels and interleaved 48 kHz stereo samples. To restore battery RAM, include a `save` byte array with the initial ROM message. Changes arrive as `{ save }`. Terminate the worker when closing the player or replacing the ROM. The standalone player demonstrates each message. [Player source](player.js)

## Scheduling

Emscripten fibers switch between emulated chips on one browser thread. The default build advances the DSP one 24-clock phase at a time until it catches up with the SMP. Both schedules use the same 32 phases in the [DSP implementation](../../ares/sfc/dsp/dsp.cpp). To compare the standard fiber schedule, build it in a separate directory.

```sh
cmake --preset wasm-sfc -B build_wasm_reference -DARES_SFC_DSP_CATCH_UP=OFF
cmake --build build_wasm_reference --target web-sfc
```

The [stack-switching experiment](tests/stack-switching/README.md) builds the upstream DSP with native Wasm continuations. Its opt-in backend requires browser support for the WasmFX proposal.
