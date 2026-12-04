const assert = require('node:assert/strict');

/** Measure actual canvas delivery with Web Audio running. A fresh browser context starts with erased SRAM. */
module.exports = async function measurePlayer(page, url, rom, inputs, checkpoints) {
  const mana = inputs.length > 0;
  const end = mana ? 9200 : 420;
  // Apply inputs between the same two frames even when a slow core misses the next display deadline.
  await page.route('**/worker.js', async route => {
    const response = await route.fetch();
    const replay = `const realDateNow = Date.now, post = self.postMessage.bind(self);
      const masks = new Map(${JSON.stringify(inputs)});
      Date.now = () => 1700000000000;
      Object.defineProperty(performance, 'now', {configurable:true, value:() => 1234.5});
      self.postMessage = (...args) => {
        if (args[0].ready) { delete performance.now; Date.now = realDateNow; }
        if (masks.has(args[0].count)) self.onmessage({data:{buttons:masks.get(args[0].count)}});
        return post(...args);
      };\n`;
    await route.fulfill({response, body: replay + await response.text()});
  });
  await page.addInitScript(({end, checkpoints}) => {
    const state = window.measurement = {times: [], hashes: {}, audible: false, audioFrames: 0, hidden: 0};
    const targets = new Set(checkpoints);
    window.Worker = class extends Worker {
      constructor(...args) {
        super(...args);
        this.addEventListener('message', ({data}) => {
          if (data.error) state.error = data.error;
          if (data.ready) state.battery = data.battery;
          if (data.audio?.length) {
            ++state.audioFrames;
            if (!state.audible) state.audible = data.audio.some(value => Math.abs(value) > 0.01);
          }
        });
      }
      postMessage(data, ...rest) {
        if (data.rom && data.save) state.restored = btoa(String.fromCharCode(...data.save));
        super.postMessage(data, ...rest);
      }
    };
    const draw = CanvasRenderingContext2D.prototype.putImageData;
    CanvasRenderingContext2D.prototype.putImageData = function(image, ...rest) {
      const result = draw.call(this, image, ...rest);
      if (state.times.length >= end) return result;
      const frame = state.times.push(performance.now());
      if (document.hidden) state.hidden++;
      if (targets.has(frame)) {
        const pixels = this.getImageData(0, 0, this.canvas.width, this.canvas.height);
        crypto.subtle.digest('SHA-256', pixels.data).then(bytes => {
          state.hashes[frame] = Array.from(new Uint8Array(bytes), b => b.toString(16).padStart(2, '0')).join('');
        });
      }
      return result;
    };
  }, {end, checkpoints});
  await page.goto(url);
  await page.bringToFront();
  await page.locator('input').setInputFiles(rom);
  await page.locator('#sound').click();
  await page.waitForFunction(({end, mana}) => {
    const state = window.measurement;
    return state.error || (state.times.length === end && (!mana || state.hashes[end]));
  }, {end, mana}, {timeout: 900000});
  const report = await page.evaluate(({end, mana}) => {
    const {times, hashes, battery, audible, audioFrames, hidden, error} = window.measurement;
    const fps = skip => (end - skip) * 1000 / (times[end - 1] - times[skip - 1]);
    const result = {fullFps: fps(60), audioFrames, audible, hidden, error,
      sound: document.querySelector('#sound').getAttribute('aria-pressed')};
    if (mana) Object.assign(result, {fieldFps: fps(8300), hashes, battery});
    return result;
  }, {end, mana});
  assert.ok(!report.error, report.error);
  assert.equal(report.hidden, 0, 'Player was backgrounded');
  assert.equal(report.sound, 'true');
  assert.ok(report.audioFrames >= end - 60, 'Missing stereo frames after warm-up');
  if (mana) {
    assert.equal(report.battery, 8192);
    assert.ok(report.audible);
    const saved = await page.evaluate(() => localStorage[Object.keys(localStorage).find(k => k.startsWith('ares:sram:'))]);
    assert.equal(Buffer.from(saved, 'base64').length, 8192);
    await page.reload();
    await page.locator('input').setInputFiles(rom);
    await page.waitForFunction(() => window.measurement.times.length >= 120);
    assert.equal(await page.evaluate(() => window.measurement.restored), saved);
    report.restoredBytes = 8192;
  }
  return report;
};
