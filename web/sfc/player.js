const status = document.getElementById('status');
const canvas = document.querySelector('canvas');
const context = canvas.getContext('2d', {alpha: false});
const sound = /** @type {HTMLButtonElement} */ (document.getElementById('sound'));
const keys = ['KeyZ', 'KeyA', 'ShiftLeft', 'Enter', 'ArrowUp', 'ArrowDown', 'ArrowLeft', 'ArrowRight', 'KeyX', 'KeyS', 'KeyQ', 'KeyW'];
const padButtons = [0, 2, 8, 9, 12, 13, 14, 15, 1, 3, 4, 5];
/** @type {Worker | undefined} */
let worker;
/** @type {AudioContext | undefined} */
let audio;
let audioTime = 0, generation = 0;
let keyboard = 0, lastButtons = -1, running = false;

const scale = /** @type {HTMLSelectElement} */ (document.getElementById('scale'));
try {
  // Keep the selected zoom across cartridges in this tab.
  const stored = sessionStorage.getItem('snes-player-scale');
  if (stored === '2' || stored === '3') scale.value = stored;
} catch { /* The player also works with storage disabled. */ }

/** Scale the reported framebuffer in whole CSS pixels and keep the backing bitmap at native resolution. */
function sizeScreen() {
  canvas.style.width = canvas.width * Number(scale.value) + 'px';
  canvas.style.height = canvas.height * Number(scale.value) + 'px';
}
sizeScreen();
scale.addEventListener('change', () => {
  sizeScreen();
  try { sessionStorage.setItem('snes-player-scale', scale.value); } catch { /* Zoom still applies to this player. */ }
});
/** Release the old machine immediately so a slow file read cannot replace a newer selection. */
function stop() {
  ++generation;
  worker?.terminate();
  worker = undefined;
  running = false;
  if (audio) void audio.close();
  audio = undefined;
  audioTime = 0;
  keyboard = 0;
  lastButtons = -1;
  sound.disabled = true;
  sound.setAttribute('aria-pressed', 'false');
  context.clearRect(0, 0, canvas.width, canvas.height);
}

/** A physical pad uses the standard browser layout. OR it with the focused player's keys. */
function sendButtons() {
  // Input may arrive while Wasm is still instantiating. Send the held state once the cartridge is ready.
  if (!running) return;
  let mask = keyboard;
  if (document.hasFocus()) {
    const pad = Array.from(navigator.getGamepads?.() || []).find(p => p?.mapping === 'standard');
    if (pad) padButtons.forEach((index, bit) => { if (pad.buttons[index]?.pressed) mask |= 1 << bit; });
  }
  if (mask !== lastButtons) {
    worker.postMessage({buttons: mask});
    lastButtons = mask;
  }
}

for (const type of ['keydown', 'keyup']) canvas.addEventListener(type, event => {
  if (!(event instanceof KeyboardEvent)) return;
  const bit = keys.indexOf(event.code === 'ShiftRight' ? 'ShiftLeft' : event.code);
  if (bit < 0) return;
  event.preventDefault();
  if (event.type === 'keydown') keyboard |= 1 << bit;
  else keyboard &= ~(1 << bit);
  sendButtons();
});
canvas.addEventListener('blur', () => { keyboard = 0; sendButtons(); });

sound.onclick = async () => {
  const mine = generation;
  try {
    audio ??= new AudioContext();
    if (sound.getAttribute('aria-pressed') === 'true') {
      worker.postMessage({sound: false});
      await audio.suspend();
    } else {
      await audio.resume();
      if (generation !== mine) return;
      audioTime = 0;
      worker.postMessage({sound: true});
    }
    if (generation === mine) {
      sound.setAttribute('aria-pressed', String(audio.state === 'running'));
      canvas.focus();
    }
  } catch (error) { if (generation === mine) status.textContent = String(error); }
};

/**
 * Reset the audio lead after an underrun or tab suspension.
 * @param {Float32Array} samples Interleaved 48 kHz stereo samples for one emulated frame.
 */
function playSamples(samples) {
  if (!samples.length || audio?.state !== 'running') return;
  const buffer = audio.createBuffer(2, samples.length / 2, 48000);
  for (let channel = 0; channel < 2; channel++) {
    const output = buffer.getChannelData(channel);
    for (let i = 0; i < output.length; i++) output[i] = samples[2 * i + channel];
  }
  if (audioTime > audio.currentTime + 0.12) return;
  if (audioTime <= audio.currentTime) audioTime = audio.currentTime + 0.045;
  const source = audio.createBufferSource();
  source.buffer = buffer;
  source.connect(audio.destination);
  source.start(audioTime);
  audioTime += buffer.duration;
}

/**
 * Key battery saves by cartridge content, including across sessions.
 * @param {ArrayBuffer | Promise<ArrayBuffer>} bytes Bytes of the selected cartridge.
 */
async function run(bytes) {
  stop();
  const mine = generation;
  status.textContent = 'Starting ares…';
  try {
    const rom = await bytes;
    if (!rom.byteLength || rom.byteLength > 0x400200) throw new Error('Choose a cartridge up to 4 MiB.');
    const digest = new Uint8Array(await crypto.subtle.digest('SHA-256', rom));
    const key = 'ares:sram:' + Array.from(digest, b => b.toString(16).padStart(2, '0')).join('');
    if (generation !== mine) return;
    let save, storageError = false;
    try {
      const stored = localStorage.getItem(key);
      if (stored) save = Uint8Array.from(atob(stored), c => c.charCodeAt(0));
    } catch { storageError = true; }
    worker = new Worker(new URL('./worker.js', import.meta.url), {type: 'module'});
    function fail(/** @type {string} */ message) {
      if (generation !== mine) return;
      stop();
      status.textContent = message;
    }
    worker.onerror = event => fail(event.message || 'The ares worker could not start.');
    worker.onmessage = (/** @type {MessageEvent<{ready?: boolean, error?: string, battery?: number, save?: Uint8Array,
      width?: number, height?: number, pixels?: Uint8Array<ArrayBuffer>, audio?: Float32Array}>} */ {data}) => {
      if (generation !== mine) return;
      if (data.error) return fail(data.error);
      if (data.ready) {
        running = true;
        sendButtons();
        sound.disabled = false;
        status.textContent = data.battery && storageError ? 'Browser saves unavailable.' : '';
        return;
      }
      if (data.save) {
        try {
          // Chunk the conversion to keep large SRAM images below the JS argument limit.
          let raw = '';
          for (let i = 0; i < data.save.length; i += 8192) raw += String.fromCharCode(...data.save.subarray(i, i + 8192));
          localStorage.setItem(key, btoa(raw));
        } catch { status.textContent = 'Browser saves unavailable.'; }
        return;
      }
      if (canvas.width !== data.width || canvas.height !== data.height) {
        canvas.width = data.width;
        canvas.height = data.height;
        sizeScreen();
      }
      context.putImageData(new ImageData(new Uint8ClampedArray(data.pixels.buffer), data.width, data.height), 0, 0);
      playSamples(data.audio);
      sendButtons();
    };
    worker.postMessage({rom, save}, [rom]);
  } catch (error) {
    if (generation === mine) status.textContent = String(error);
  }
}

// Browsers suspend a page and its workers together when retaining it for Back/Forward navigation.
window.addEventListener('pagehide', event => { if (!event.persisted) stop(); });
status.textContent = 'Choose a local .sfc or .smc file.';
const fileInput = document.querySelector('input');
fileInput.onchange = () => {
  const file = fileInput.files[0];
  if (!file) return;
  // Check the file size before allocating a buffer for an arbitrary local selection.
  if (file.size > 0x400200) {
    stop();
    status.textContent = 'Choose a cartridge up to 4 MiB.';
    return;
  }
  void run(file.arrayBuffer());
};
