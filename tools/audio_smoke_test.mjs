/**
 * TruckRoadMP — UI sound engine smoke test (Node, no browser needed)
 *
 * Boots src/js/audio.js against a WebAudio stub and proves:
 *   1. the real CC0 WAV files on disk are fetched and decoded (no synthesis)
 *   2. playback goes through createBufferSource + createGain
 *   3. the master gain honours the 0.30 default and the per-sound relative gain
 *   4. hideForGame (setSuspended) fully silences the engine — zero buffer sources
 *   5. the sound switch (setEnabled) silences the engine too
 *   6. createOscillator / createPeriodicWave are never used
 *
 * Usage: node tools/audio_smoke_test.mjs
 * Exit code 0 = all assertions passed.
 */

import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';

const HERE = dirname(fileURLToPath(import.meta.url));
const REPO = join(HERE, '..');
const SOUNDS = join(REPO, 'src', 'assets', 'sounds');

let failures = 0;
let checks = 0;
function check(label, ok, detail = '') {
  checks++;
  if (!ok) failures++;
  console.log(`  [${ok ? 'PASS' : 'FAIL'}] ${label}${detail ? ' :: ' + detail : ''}`);
}

// ---------------------------------------------------------------------------
// WebAudio stub that records every call
// ---------------------------------------------------------------------------
const log = {
  sources: [],
  gains: [],
  decodeCalls: [],
  suspendCalls: 0,
  resumeCalls: 0,
  started: [],
  oscillatorCalls: 0,
  periodicWaveCalls: 0
};

class StubAudioContext {
  constructor() {
    this.state = 'running';
    this.currentTime = 0;
    this.destination = { name: 'destination' };
  }
  createBufferSource() {
    const rec = { started: false };
    log.sources.push(rec);
    return {
      buffer: null,
      connect() {},
      start() { rec.started = true; log.started.push(rec); }
    };
  }
  createGain() {
    const g = { gain: { setValueAtTime(v, t) { g.value = v; } }, value: 0, connect() {} };
    log.gains.push(g);
    return g;
  }
  createOscillator() { log.oscillatorCalls++; throw new Error('createOscillator must never be used'); }
  createPeriodicWave() { log.periodicWaveCalls++; throw new Error('createPeriodicWave must never be used'); }
  decodeAudioData(buf) {
    log.decodeCalls.push(buf.byteLength);
    return Promise.resolve({ duration: 0.2, length: 8820, sampleRate: 44100, numberOfChannels: 1 });
  }
  suspend() { log.suspendCalls++; this.state = 'suspended'; return Promise.resolve(); }
  resume() { log.resumeCalls++; this.state = 'running'; return Promise.resolve(); }
  close() { this.state = 'closed'; return Promise.resolve(); }
}

const realSetTimeout = globalThis.setTimeout.bind(globalThis);
const sleep = (ms) => new Promise((r) => realSetTimeout(r, ms));

globalThis.window = {
  AudioContext: StubAudioContext,
  addEventListener() {},
  removeEventListener() {}
};
globalThis.AudioContext = StubAudioContext;

// The fallback <audio> element must NOT be needed once the WAVs are decoded.
let htmlAudioCreated = 0;
globalThis.Audio = class {
  constructor() { htmlAudioCreated++; this.volume = 1; this.currentTime = 0; }
  play() { return Promise.resolve(); }
  pause() {}
  addEventListener() {}
};

// Serve the REAL wav files from disk.
const fetched = [];
globalThis.fetch = async (path) => {
  fetched.push(path);
  const buf = readFileSync(join(SOUNDS, path.split('/').pop()));
  return { ok: true, arrayBuffer: async () => buf.buffer.slice(buf.byteOffset, buf.byteOffset + buf.byteLength) };
};

// ---------------------------------------------------------------------------
// Boot the real module
// ---------------------------------------------------------------------------
const code = readFileSync(join(REPO, 'src', 'js', 'audio.js'), 'utf8');
(0, eval)(code);

const soundFX = globalThis.window.soundFX;
check('audio.js exposed window.soundFX', Boolean(soundFX), '');

// ---------------------------------------------------------------------------
// 1. Defaults
// ---------------------------------------------------------------------------
check('default master volume is 0.30', Math.abs(soundFX.getVolume() - 0.30) < 1e-9,
  String(soundFX.getVolume()));
check('sound engine starts enabled', soundFX.isEnabled() === true, '');

// ---------------------------------------------------------------------------
// 2/3. Real files are fetched + decoded, then played through buffer sources
// ---------------------------------------------------------------------------
soundFX.ensureInit();
await sleep(120);   // let the 5 WAV fetches + decodes settle

check('all five UI WAV files were fetched',
  fetched.length === 5 && fetched.every((p) => p.startsWith('assets/sounds/ui_')),
  fetched.join(', '));
check('every fetched file was decoded with decodeAudioData',
  log.decodeCalls.length === 5, `${log.decodeCalls.length} decode call(s)`);
check('no oscillator / periodic wave was ever created',
  log.oscillatorCalls === 0 && log.periodicWaveCalls === 0,
  `osc=${log.oscillatorCalls} wave=${log.periodicWaveCalls}`);

log.sources.length = 0;
log.gains.length = 0;
soundFX.playClick();
check('playClick() started exactly one buffer source', log.sources.length === 1,
  `${log.sources.length} source(s)`);
check('the buffer source was started', log.started.length === 1, `${log.started.length} started`);
check('no HTMLAudioElement fallback was needed', htmlAudioCreated === 0,
  `${htmlAudioCreated} created`);
check('the gain equals 0.30 (master) x 0.85 (click relative gain)',
  log.gains.length === 1 && Math.abs(log.gains[0].value - 0.30 * 0.85) < 1e-6,
  log.gains.length ? String(log.gains[0].value) : 'no gain node');

// Volume changes are honoured
log.gains.length = 0;
soundFX.setVolume(0.5);
soundFX.playClick();
check('the gain follows a changed master volume (0.50 x 0.85)',
  log.gains.length === 1 && Math.abs(log.gains[0].value - 0.5 * 0.85) < 1e-6,
  log.gains.length ? String(log.gains[0].value) : 'no gain node');
soundFX.setVolume(0.30);

// ---------------------------------------------------------------------------
// 4. hideForGame -> the engine is suspended and completely silent
// ---------------------------------------------------------------------------
const suspendsBefore = log.suspendCalls;
soundFX.setSuspended(true);
await sleep(20);
check('hideForGame suspended the AudioContext', log.suspendCalls > suspendsBefore,
  `${log.suspendCalls} suspend call(s)`);

log.sources.length = 0;
log.gains.length = 0;
soundFX.playClick();
soundFX.playHover();
soundFX.playConfirm();
soundFX.playError();
soundFX.playSwitch();
check('while suspended NO buffer source is created (0 % CPU, fully muted)',
  log.sources.length === 0 && log.gains.length === 0,
  `sources=${log.sources.length} gains=${log.gains.length}`);
check('while suspended no HTMLAudioElement fallback plays either', htmlAudioCreated === 0,
  `${htmlAudioCreated} created`);

// ---------------------------------------------------------------------------
// 5. The sound switch silences the engine too
// ---------------------------------------------------------------------------
soundFX.setSuspended(false);
await sleep(10);
soundFX.setEnabled(false);
await sleep(10);
log.sources.length = 0;
soundFX.playClick();
check('with the sound switch off nothing is played',
  log.sources.length === 0, `${log.sources.length} source(s)`);
soundFX.setEnabled(true);

// ---------------------------------------------------------------------------
// 6. Volume clamping
// ---------------------------------------------------------------------------
soundFX.setVolume(5);
check('setVolume clamps above 1.0', soundFX.getVolume() === 1, String(soundFX.getVolume()));
soundFX.setVolume(-3);
check('setVolume clamps below 0.0', soundFX.getVolume() === 0, String(soundFX.getVolume()));
soundFX.setVolume(Number.NaN);
check('setVolume ignores NaN', soundFX.getVolume() === 0, String(soundFX.getVolume()));
soundFX.setVolume(0.30);

// ---------------------------------------------------------------------------
// 7. The volume slider preview path (app.js -> soundFX.playSwitch)
// ---------------------------------------------------------------------------
log.sources.length = 0;
log.gains.length = 0;
soundFX.playSwitch();
check('playSwitch() (used by the slider preview) produces one buffer source',
  log.sources.length === 1, `${log.sources.length} source(s)`);
check('the preview gain equals 0.30 x 0.70 (switch relative gain)',
  log.gains.length === 1 && Math.abs(log.gains[0].value - 0.30 * 0.70) < 1e-6,
  log.gains.length ? String(log.gains[0].value) : 'no gain node');

console.log('\n' + '='.repeat(70));
console.log(failures === 0
  ? `RESULT: ALL ${checks} CHECKS PASSED`
  : `RESULT: ${failures}/${checks} CHECKS FAILED`);
console.log('='.repeat(70));
process.exit(failures === 0 ? 0 : 1);
