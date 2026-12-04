# SNES Wasm stack-switching experiment

The wiki player needs Emscripten fibers and the DSP catch-up schedule for its supported stable browsers. Chrome 158 can run the upstream DSP using the opt-in WasmFX backend. It requires an experimental V8 flag.

## Emulator results

Across 45 unpaced worker runs and 45 foreground player runs, the direct-switch build reached 60.10 fps on the full Secret of Mana route. It also sustained 60.11 fps during continuous APU-port polling, where the wiki build dropped to 30.72 fps. All emulator timings below used Chrome with the WasmFX flag, on the same machine.

A pairs Asyncify with the upstream DSP. B pairs WasmFX with that same DSP. C pairs Asyncify with the wiki's DSP catch-up schedule. Their release Wasm modules are 1,999,871, 1,302,355 and 1,990,860 bytes respectively.

The three builds matched the ten native Mana framebuffer checkpoints, including both movement checkpoints, and the full stereo stream through frame 9,200. The stream covered 58,782,648 bytes with an ordered frame-digest SHA-256 of `02122e04370fd28e06673c1bb34408826d4d18ccd93eb81f0cb2874fd55da8a1`. All nine foreground Mana runs reloaded the exact 8,192 saved bytes. Every framebuffer and stereo frame also matched across builds for the four demo workloads. [Native checkpoint hashes](mana-checkpoints.json) · [Per-run measurements, module and cartridge hashes](results-2026-12-03.json)

Core time covers the unpaced `_step()` call. Delivered fps measures foreground canvas draws with Web Audio running. Each row gives the median of three independent runs for each metric, except the over-budget column, which sums the counts. The full route includes frames 61-9,200, the waterfall includes frames 8,301-9,200, and each demo includes frames 61-420.

### Secret of Mana

| Workload | Build | Median core ms | p95 core ms | Frames over 16.64 ms, three runs | Switches/frame | Delivered fps |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Secret of Mana | A | 34.4 | 35.1 | 27,420 | 35,287.1 | 25.14 |
| Secret of Mana | B | 5.2 | 5.5 | 0 | 35,287.1 | 60.10 |
| Secret of Mana | C | 6.1 | 6.5 | 294 | 1,167.3 | 59.49 |
| Waterfall | A | 34.4 | 35.0 | 2,700 | 35,169.8 | 25.18 |
| Waterfall | B | 5.3 | 5.5 | 0 | 35,169.8 | 60.10 |
| Waterfall | C | 6.2 | 6.4 | 0 | 1,050.0 | 60.10 |

### Compendium demos

| Workload | Build | Median core ms | p95 core ms | Frames over 16.64 ms, three runs | Switches/frame | Delivered fps |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| RNG | A | 31.7 | 32.5 | 1,080 | 35,169.8 | 26.59 |
| RNG | B | 4.3 | 4.5 | 0 | 35,169.8 | 60.09 |
| RNG | C | 4.5 | 4.7 | 0 | 1,050.0 | 60.12 |
| DSP voice | A | 32.9 | 33.3 | 1,080 | 35,169.8 | 25.91 |
| DSP voice | B | 4.3 | 4.5 | 0 | 35,169.8 | 60.11 |
| DSP voice | C | 4.7 | 4.9 | 0 | 1,050.0 | 60.10 |
| Affine reveal | A | 32.4 | 33.1 | 1,080 | 35,169.9 | 26.74 |
| Affine reveal | B | 4.3 | 4.4 | 0 | 35,169.9 | 60.12 |
| Affine reveal | C | 4.5 | 4.7 | 0 | 1,050.0 | 60.11 |

### APU polling stress

| Workload | Build | Median core ms | p95 core ms | Frames over 16.64 ms, three runs | Switches/frame | Delivered fps |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Continuous APU polling | A | 59.7 | 60.3 | 1,080 | 48,326.1 | 15.54 |
| Continuous APU polling | B | 5.1 | 5.3 | 0 | 48,326.1 | 60.11 |
| Continuous APU polling | C | 26.5 | 27.1 | 1,080 | 14,206.3 | 30.72 |

## Browser probe

Tested December 3, 2026 on an Apple M1 Max with 64 GiB RAM and macOS 26.7.3 (25G342). Each probe runs in a dedicated module worker. Both implementations call a nested handoff function, check its local after resumption, and return to the worker. After warm-up, the worker checks five batches of 200,000 peer handoffs each. Timings include entering and leaving each batch.

| Browser | Wasm feature flags | Direct switch | Emscripten control, median ns/handoff |
| --- | --- | --- | ---: |
| Chrome 158.0.8127.107 | Defaults | Compiler reports core stack switching disabled | 259.5 |
| Firefox 160.0.1 | Defaults | Compiler rejects continuation type at offset 19 | 350 |
| Safari 27.2 | Defaults | Compiler rejects continuation type at byte 19 | 170 |

**Experimental Chrome.** With `--js-flags=--wasm-wasmfx`, V8 15.8.62.84 completed every handoff. In a single Chrome session, the five Asyncify batches took 289, 244, 258.5, 259 and 259.5 ns/handoff. The direct-switch batches took 24, 23, 21, 21.5 and 20.5 ns/handoff. The medians were 259 and 21.5 ns/handoff, a 12.0x speedup. Chrome and Firefox used headless profiles for the browser probes. Safari used the desktop application.

A separate CLI check on Node 26.13.1 (V8 14.6.202.34-node.40) with its experimental WasmFX flag stopped in an unimplemented compiler path before returning a count.

The 276-byte proposal module uses wasm-tools 1.264.0 and has SHA-256 `0e289f0fa9e2b0288f07f1c6b7386ea6068af9ab4f47c614406ce6081cd49dd0`. It needs no linker. The control uses Emscripten 4.0.20, Clang 22.0.0git and LLD 22.0.0 (LLVM `d163988dd283`). The emulator candidate adds Binaryen 134.a for the final module merge. The Binaryen version bundled with this SDK cannot decode the proposal's direct `switch` opcode. [Proposal](https://github.com/WebAssembly/stack-switching/blob/main/proposals/stack-switching/Explainer.md) · [Emscripten fiber API](https://emscripten.org/docs/api_reference/fiber.h.html)

Run the probe from the ares repository root with those tools on the path.

```sh
probe="$PWD/web/sfc/tests/stack-switching"
out="$PWD/build/stack-switching-probe"
mkdir -p "$out"
cp "$probe/index.html" "$probe/worker.js" "$out/"
wasm-tools parse "$probe/switch.wat" -o "$out/switch.wasm"
wasm-tools validate --features stack-switching "$out/switch.wasm"
emcc "$probe/asyncify.c" -O3 --no-entry -sBINARYEN_EXTRA_PASSES=--inline-max-combined-binary-size=0 \
  -sASYNCIFY -sMODULARIZE -sEXPORT_ES6 \
  -sENVIRONMENT=worker -sEXPORTED_FUNCTIONS=_run,_completed -o "$out/asyncify.mjs"
python3 -m http.server 8080 --bind 127.0.0.1 --directory "$out"
```

Open the local server and run both links. The result distinguishes a compile rejection, a runtime error and a completed count.

The Binaryen inlining limit applies only to the microbenchmark. With LLVM's `noinline` attribute alone, Binaryen folds the suspended handoff into the loop. Disassembling the measured modules with `wasm-tools print` shows a direct call from the loop to a distinct handoff function in both. The Asyncify handoff calls the fiber-swap import and the WasmFX handoff executes `switch`. The matched Asyncify module has SHA-256 `5301a32dfdfbdfe4fd8bbd93ce019cd79a9ee9cf2c596624ec47f1ba2a5a8aad`.

## Build the three emulator variants

Use the `WASM` branch at base `8d74b85e3` and the host sourcery build described in the [browser build instructions](../../README.md). The overlay script checks each input against its upstream Git blob and preserves the normal include paths. It supplies upstream `dsp.cpp`, `dsp.hpp` and `smp/timing.cpp` to Clang. The catch-up option alone still compiles the refactored phase loop.

```sh
python3 "$probe/upstream-dsp.py" build/stack-switching-upstream
overlay="$PWD/build/stack-switching-upstream/overlay.cmake"
cmake --fresh --preset wasm-sfc -B build/stack-switching-A -DARES_SFC_DSP_CATCH_UP=OFF -DCMAKE_PROJECT_INCLUDE="$overlay"
cmake --fresh --preset wasm-sfc -B build/stack-switching-B -DARES_SFC_DSP_CATCH_UP=OFF -DCMAKE_PROJECT_INCLUDE="$overlay" \
  -DARES_WASM_STACK_SWITCHING=ON -DWASM_MERGE="$(command -v wasm-merge)"
cmake --fresh --preset wasm-sfc -B build/stack-switching-C
for variant in A B C; do cmake --build "build/stack-switching-$variant" --target web-sfc; done
```

A uses Asyncify and the upstream DSP. B changes libco to WasmFX. C uses the published Asyncify and DSP catch-up configuration. All three use Release, thin LTO, the performance PPU and the same worker/player. A and B produced byte-identical SNES unity objects (SHA-256 `40fd45eed58edebb8a5b239a44092864a8a5871236fe24b031412a4d5cd29635`). B's final module has a `switch` between chips and a `resume`/`suspend` pair at the worker boundary. Its imports contain no fiber-swap or Asyncify helpers. The C stack pointer travels with each Wasm continuation.

The candidate still uses Emscripten to compile and link the C++ core against its sysroot, export the host entry points and instantiate Wasm from the worker. B imports 17 functions from `env` and eight from `wasi_snapshot_preview1`. They cover clocks, heap growth, C++ exceptions, longjmp, signal handling and file-descriptor operations. The worker also uses the generated heap view after memory growth. A full toolchain replacement would need implementations of these contracts and the fixed-seed regression checks below.

## Exercise the libco contract

The same C backend and Wasm adapter can be linked to a small test. It runs 16 rounds in a single worker and checks current fiber identity, nested locals, linear stack spills, re-entry from the host, reset in caller-supplied storage, and slot reuse.

```sh
emcc -I . -DARES_WASM_STACK_SWITCHING -O3 --no-entry -lexports.js -Wl,--export=__stack_pointer \
  -sMODULARIZE -sEXPORT_ES6 -sENVIRONMENT=worker -sEXPORTED_FUNCTIONS=_run \
  libco/libco.c "$probe/libco-check.c" -o "$out/check.mjs"
wasm-tools parse libco/wasmfx.wat -o "$out/fibers.wasm"
wasm-merge "$out/check.wasm" core "$out/fibers.wasm" env --enable-stack-switching \
  --enable-reference-types --enable-gc --enable-exception-handling -o "$out/checked.wasm"
mv "$out/checked.wasm" "$out/check.wasm"
```

Select **libco reset and stack checks** on the probe page in flagged Chrome.

## Reproduce the cartridge runs

Serve each build's `public` directory on localhost. The harness uses Playwright with an installed Chrome and opens ROMs through a local file input. If Playwright lives outside the ares checkout, set `NODE_PATH` to its containing `node_modules` directory. Use `demo` for the wiki's RNG, DSP voice, affine reveal and APU polling cartridges. The polling ROM is the RNG pilot assembled with `LDA.w $2140` immediately before `BRA .Idle`. The tested image has SHA-256 `de7e87368bdb84b9b081717e3419e6ad79fa3b30f16d8d6df885e8db45520913`.

```sh
node "$probe/measure.cjs" "$player_url" "$rom" mana check
node "$probe/measure.cjs" "$player_url" "$rom" mana time
node "$probe/measure.cjs" "$player_url" "$rom" mana pace
```

`check` hashes each frame's stereo buffer, then hashes the ordered frame digests. It also hashes every demo framebuffer or the ten native Mana checkpoints. `time` runs the same unpaced route without hashing. Use one `check` and two `time` runs per variant. `pace` measures consecutive canvas presentations independently with Web Audio running and Chrome's speaker output muted. A test wrapper delivers each controller transition after the numbered worker frame, checks the displayed pixels against the native route, and verifies that reloading supplies the stored 8,192 bytes. Use three paced runs per variant.
