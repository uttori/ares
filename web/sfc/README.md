# Super Famicom in the browser

This frontend runs ares in a dedicated Web Worker. It accepts local LoROM and HiROM cartridges up to 4 MiB, including images with a 512-byte copier header. The loader supports standard ROM and RAM boards. Enhancement-chip boards require additional cartridge mapping.

## Build and run

Activate Emscripten 4.0.20 so that `emcc` and `em++` are on PATH. From the repository root, run these commands with Python 3.

```sh
python3 web/sfc/build.py build/wasm-sfc
python3 -m http.server 8080 --bind 127.0.0.1 --directory build/wasm-sfc/public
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

Emscripten fibers switch between emulated chips on one browser thread. The default build advances the DSP one 24-clock phase at a time until it catches up with the SMP. The build derives the phases from the original DSP instruction order and checks all 32 yield points. Pass `--reference` to build with the original fiber schedule for comparison.
