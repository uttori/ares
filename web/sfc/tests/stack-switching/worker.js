// One backend per dedicated worker so module startup and the other runtime stay out of the timing.
self.onmessage = async ({data: backend}) => {
  let stage = 'load';
  try {
    if (backend === 'libco') {
      const {default: createCheck} = await import('./check.mjs');
      const core = await createCheck();
      stage = 'execute';
      for (let i = 0; i < 16; i++) {
        if (core._run() !== 7) throw new Error('Lost a fiber during reset');
      }
      self.postMessage({backend, passed: 16});
      return;
    }
    let run;
    if (backend === 'switch') {
      const response = await fetch('./switch.wasm');
      if (!response.ok) throw new Error(`switch.wasm: HTTP ${response.status}`);
      const bytes = await response.arrayBuffer();
      stage = 'compile';
      const module = await WebAssembly.compile(bytes);
      stage = 'instantiate';
      run = (await WebAssembly.instantiate(module)).exports.run;
    } else if (backend === 'asyncify') {
      const {default: createControl} = await import('./asyncify.mjs');
      const core = await createControl();
      run = (count) => {
        core._run(count);
        return core._completed();
      };
    } else {
      throw new Error('Unknown backend');
    }

    stage = 'execute';
    // An odd count returns from the other fiber. Later calls reuse the same instance.
    for (const count of [0, 1, 2, 3, 10_001]) {
      if (run(count) !== count) throw new Error(`Warm-up count mismatch at ${count}`);
    }
    const handoffs = 200_000;
    const nsPerHandoff = [];
    for (let i = 0; i < 5; i++) {
      const start = performance.now();
      const actual = run(handoffs);
      const elapsed = performance.now() - start;
      if (actual !== handoffs) throw new Error(`Expected ${handoffs}, returned ${actual}`);
      nsPerHandoff.push(elapsed * 1e6 / handoffs);
    }
    self.postMessage({backend, handoffs, nsPerHandoff, medianNs: [...nsPerHandoff].sort((a, b) => a - b)[2]});
  } catch (error) {
    self.postMessage({backend, stage, error: String(error)});
  }
};
