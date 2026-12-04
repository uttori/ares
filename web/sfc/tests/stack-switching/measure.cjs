// Run a served release build in a dedicated Chrome worker. ROMs enter via the local file picker.
const assert = require('node:assert/strict');
const {createHash} = require('node:crypto');
const {readFileSync} = require('node:fs');
const {join} = require('node:path');
const {chromium} = require('playwright');

async function main() {
  const [url, rom, workload, mode] = process.argv.slice(2);
  assert.ok(url && rom && ['demo', 'mana'].includes(workload) && ['check', 'time', 'pace'].includes(mode),
    'Usage: node measure.cjs <player URL> <local ROM> <demo|mana> <check|time|pace>');
  const player = new URL(url);
  assert.ok(['http:', 'https:'].includes(player.protocol) && ['localhost', '127.0.0.1', '[::1]'].includes(player.hostname),
    'Serve the build on loopback before selecting a local cartridge');
  const inputs = workload === 'mana' ? require('./mana-inputs.cjs') : [];
  const native = workload === 'mana' ? require('./mana-checkpoints.json') : {};
  const checkpoints = Object.keys(native).map(Number);
  if (workload === 'mana') {
    assert.equal(createHash('sha256').update(readFileSync(rom)).digest('hex'),
      '4c15013131351e694e05f22e38bb1b3e4031dedac77ec75abecebe8520d82d5f', 'Expected Secret of Mana (USA)');
  }
  const browser = await chromium.launch({channel: 'chrome', chromiumSandbox: true, headless: mode !== 'pace',
    args: ['--js-flags=--wasm-wasmfx', '--mute-audio']});
  try {
    const context = await browser.newContext({serviceWorkers: 'block'});
    // The player only needs local assets. Keep cartridge and battery data inside this browser.
    await context.route('**/*', route => {
      const request = route.request();
      if (request.method() !== 'GET' || new URL(request.url()).origin !== player.origin) return route.abort();
      return route.continue();
    });
    const page = await context.newPage();
    if (mode === 'pace') {
      const measurePlayer = require('./measure-player.cjs');
      const report = await measurePlayer(page, url, rom, inputs, checkpoints);
      if (workload === 'mana') assert.deepEqual(report.hashes, native, 'Native framebuffer mismatch');
      console.log(JSON.stringify(report));
      return;
    }
    await page.goto(url);
    const file = await page.evaluateHandle(() => Object.assign(document.createElement('input'), {type: 'file'}));
    await file.asElement().setInputFiles(rom);
    const source = readFileSync(join(__dirname, 'measure-worker.js'), 'utf8');
    const report = await page.evaluate(async ({source, file, mana, check, inputs, checkpoints}) => {
      const workerUrl = URL.createObjectURL(new Blob([source], {type: 'text/javascript'}));
      const worker = new Worker(workerUrl, {type: 'module'});
      let timeout;
      try {
        const rom = await file.files[0].arrayBuffer();
        return await new Promise((resolve, reject) => {
          // The page can still stop a stuck Wasm worker that never returns to its own event loop.
          timeout = setTimeout(() => reject(new Error('No benchmark result in 15 minutes')), 900_000);
          worker.onerror = event => reject(new Error(event.message));
          worker.onmessage = ({data}) => resolve(data);
          worker.postMessage({url: new URL('./ares.mjs', location.href).href, rom, mana, check, inputs, checkpoints}, [rom]);
        });
      } finally {
        clearTimeout(timeout);
        worker.terminate();
        URL.revokeObjectURL(workerUrl);
      }
    }, {source, file, mana: workload === 'mana', check: mode === 'check', inputs, checkpoints});
    assert.ok(!report.error, report.error);
    if (mode === 'check' && workload === 'mana') assert.deepEqual(report.native, native, 'Native framebuffer mismatch');
    console.log(JSON.stringify(report));
  } finally { await browser.close(); }
}
main().catch(error => { console.error(error); process.exitCode = 1; });
