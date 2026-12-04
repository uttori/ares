// Unpaced measurement. The worker borrows core pointers only until the next step.
self.onmessage = async ({data: {url, rom, mana, check, inputs, checkpoints}}) => {
  try {
    const now = performance.now.bind(performance);
    // The power-on entropy reads both clocks. Keep timing measurements on the real clock.
    Object.defineProperty(performance, 'now', {value: () => 1234.5});
    Date.now = () => 1700000000000;
    const {default: createAres} = await import(url);
    const core = await createAres();
    const ptr = core._malloc(rom.byteLength);
    core.HEAPU8.set(new Uint8Array(rom), ptr);
    if (!core._boot(ptr, rom.byteLength)) throw new Error('Cartridge failed to boot');
    core._free(ptr);
    core._sound(1);

    // Inputs take effect on the frame after the wiki acceptance test sends each canvas key event.
    const keys = new Map(inputs);
    const targets = new Set(checkpoints);
    const frames = mana ? 9200 : 420;
    const video = [], audio = [], times = [], switches = [], native = {};
    const digest = async bytes => new Uint8Array(await crypto.subtle.digest('SHA-256', bytes));
    const hex = bytes => Array.from(bytes, b => b.toString(16).padStart(2, '0')).join('');
    let audioBytes = 0;
    for (let frame = 1; frame <= frames; frame++) {
      if (keys.has(frame - 1)) core._buttons(keys.get(frame - 1));
      const before = core._switch_count();
      const start = now();
      core._step();
      times.push(now() - start);
      switches.push((core._switch_count() - before) >>> 0);
      if (core._frames() !== frame) throw new Error('Missing video at frame ' + frame);
      if (!check) continue;
      const sample = core._samples(), length = core._sample_count() * 4;
      audio.push(await digest(core.HEAPU8.subarray(sample, sample + length)));
      audioBytes += length;
      if (!mana || targets.has(frame)) {
        const offset = core._pixels(), size = core._width() * core._height() * 4;
        const hash = await digest(core.HEAPU8.subarray(offset, offset + size));
        video.push(hash);
        if (mana) native[frame] = hex(hash);
      }
    }
    async function streamHash(parts) {
      const bytes = new Uint8Array(parts.length * 32);
      parts.forEach((part, i) => bytes.set(part, i * 32));
      return hex(await digest(bytes));
    }
    // Frame indices are one-based. Drop 1-60 for the full route and 1-8300 for the waterfall.
    function windowStats(skip) {
      const samples = times.slice(skip).sort((a, b) => a - b);
      const count = samples.length;
      return {frames: count, median: samples[Math.ceil(count / 2) - 1], p95: samples[Math.ceil(.95 * count) - 1],
        over: samples.filter(ms => ms > 16.64).length,
        switches: switches.slice(skip).reduce((sum, n) => sum + n, 0) / count};
    }
    const report = {full: windowStats(60)};
    if (mana) report.field = windowStats(8300);
    if (check) Object.assign(report, {native, audioBytes, audio: await streamHash(audio), video: await streamHash(video)});
    self.postMessage(report);
  } catch (error) { self.postMessage({error: String(error)}); }
};
