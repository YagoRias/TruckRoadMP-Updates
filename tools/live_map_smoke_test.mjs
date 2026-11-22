/**
 * TruckRoadMP — Live Map behavioural smoke test (Node, no browser needed)
 *
 * Boots src/js/live_map.js against a minimal DOM/Canvas stub and proves:
 *   1. parseHostPort() completes a bare IP with port 24699
 *   2. the local server scan probes BOTH 24699 and 7777 and keeps the online one
 *   3. a reachable server tab is flagged .online (green) and shows its port
 *   4. a custom IP:Port immediately triggers the 0x17 live-directory pull
 *   5. cities flagged backed=false are NOT painted on the canvas
 *   6. no requestAnimationFrame loop is ever scheduled
 *
 * Usage: node tools/live_map_smoke_test.mjs
 * Exit code 0 = all assertions passed.
 */

import { readFileSync } from 'node:fs';
import { fileURLToPath } from 'node:url';
import { dirname, join } from 'node:path';

const HERE = dirname(fileURLToPath(import.meta.url));
const REPO = join(HERE, '..');
const SRC_JS = join(REPO, 'src', 'js', 'live_map.js');

let failures = 0;
let checks = 0;
function check(label, ok, detail = '') {
  checks++;
  if (!ok) failures++;
  console.log(`  [${ok ? 'PASS' : 'FAIL'}] ${label}${detail ? ' :: ' + detail : ''}`);
}

// ---------------------------------------------------------------------------
// Minimal DOM / Canvas stub
// ---------------------------------------------------------------------------
const arcCalls = [];
const ctxStub = {
  save() {}, restore() {}, scale() {}, translate() {}, rotate() {},
  fillRect() {}, beginPath() {}, closePath() {}, fill() {}, stroke() {},
  moveTo() {}, lineTo() {}, rect() {}, clip() {}, setLineDash() {},
  drawImage() {}, createLinearGradient() { return { addColorStop() {} }; },
  measureText(t) { return { width: String(t).length * 6 }; },
  fillText() {}, strokeText() {},
  arc(x, y, r) { arcCalls.push({ x, y, r }); },
  fillStyle: '', strokeStyle: '', lineWidth: 1, font: '',
  textAlign: '', textBaseline: '', lineJoin: '', miterLimit: 0,
  imageSmoothingEnabled: true, imageSmoothingQuality: 'high'
};

const elements = new Map();
function makeEl(id) {
  const el = {
    id,
    value: '',
    textContent: '',
    innerHTML: '',
    style: {},
    _ev: {},
    classList: {
      _s: new Set(),
      add(c) { this._s.add(c); },
      remove(c) { this._s.delete(c); },
      toggle(c, on) {
        if (on === undefined) { this._s.has(c) ? this._s.delete(c) : this._s.add(c); }
        else { on ? this._s.add(c) : this._s.delete(c); }
      },
      contains(c) { return this._s.has(c); }
    },
    addEventListener(t, f) { (this._ev[t] ||= []).push(f); },
    removeEventListener() {},
    getBoundingClientRect() { return { left: 0, top: 0, width: 800, height: 600 }; },
    getContext() { return ctxStub; },
    focus() {},
    setAttribute() {}, getAttribute() { return null; }
  };
  elements.set(id, el);
  return el;
}
for (const id of [
  'liveMapCanvas', 'mapSrvEurope1', 'mapSrvLocal', 'mapSrvCustom', 'mapSrvEvents',
  'mapEntityList', 'mapListHeading', 'mapListCount', 'mapSrvEurope1Count',
  'mapSrvLocalCount', 'mapSrvCustomCount', 'mapWorldClock', 'mapWorldWeather',
  'mapWorldLimit', 'mapCustomHostInput', 'mapSearchInput', 'mapTooltip',
  'mapSidebar', 'btnToggleMapListText', 'mapLayersPopover', 'mapSubTabPlayers',
  'mapSubTabEvents'
]) makeEl(id);

const docListeners = {};
globalThis.document = {
  getElementById: (id) => elements.get(id) || null,
  querySelectorAll: () => [],
  createElement: () => makeEl('dyn'),
  addEventListener: (t, f) => { (docListeners[t] ||= []).push(f); },
  removeEventListener() {},
  documentElement: { classList: { add() {}, remove() {}, toggle() {} } },
  body: { appendChild() {} }
};

let rafCount = 0;
globalThis.requestAnimationFrame = (cb) => { rafCount++; return ++rafCount; };
globalThis.cancelAnimationFrame = () => {};
// Keep the REAL timer for the test's own waits: live_map.js must not schedule
// anything itself, but the harness still needs real async waits.
const realSetTimeout = globalThis.setTimeout.bind(globalThis);
globalThis.setInterval = () => 0;
globalThis.clearInterval = () => {};
globalThis.setTimeout = (fn) => { fn(); return 0; };
globalThis.clearTimeout = () => {};
const sleep = (ms) => new Promise((r) => realSetTimeout(r, ms));

const store = new Map();
globalThis.localStorage = {
  getItem: (k) => (store.has(k) ? store.get(k) : null),
  setItem: (k, v) => store.set(k, String(v)),
  removeItem: (k) => store.delete(k)
};

class StubImage {
  set src(_v) { this._src = _v; }
  get src() { return this._src; }
}
globalThis.Image = StubImage;

// ---------------------------------------------------------------------------
// Stub API: the live directory answers ONLY on 127.0.0.1:7777
// ---------------------------------------------------------------------------
const directoryCalls = [];
globalThis.window = {
  devicePixelRatio: 1,
  t: (k) => k,
  addEventListener() {},
  removeEventListener() {},
  showToast: (msg) => { globalThis.__toasts.push(msg); },
  api: {
    getLiveDirectory: async (host, port) => {
      directoryCalls.push(`${host}:${port}`);
      if (host === '127.0.0.1' && port === 7777) {
        return {
          host: '127.0.0.1', port: 7777, online: true, pingMs: 3,
          data: { players_online: 7, max_players: 128, players: [], events: [] }
        };
      }
      return { host, port, online: false, pingMs: 0, data: null };
    }
  }
};
globalThis.__toasts = [];

// The meta fetch returns two probe cities: one backed, one not.
const META_STUB = {
  version: '1.59.1.3',
  bounds: { minX: -76000, maxX: 84000, minZ: -74000, maxZ: 86000, width: 4096, height: 4096 },
  cities: [
    { name: 'BackedCity', x: 0, z: 0, pop: 500000, country: 'germany', hub: true, backed: true },
    { name: 'GhostCity', x: 40000, z: 40000, pop: 900000, country: 'turkey', hub: true, backed: false }
  ],
  countries: [],
  ncz: []
};
globalThis.fetch = async () => ({ ok: true, json: async () => META_STUB });

// ---------------------------------------------------------------------------
// Boot the real module
// ---------------------------------------------------------------------------
const code = readFileSync(SRC_JS, 'utf8');
(0, eval)(code);

const LiveMap = globalThis.window.LiveMap;
check('live_map.js exposed window.LiveMap', Boolean(LiveMap), '');

// ---------------------------------------------------------------------------
// 1. parseHostPort
// ---------------------------------------------------------------------------
const bare = LiveMap.parseHostPort('192.168.1.10');
check('bare IP is completed with port 24699',
  bare && bare.host === '192.168.1.10' && bare.port === 24699, JSON.stringify(bare));
const withPort = LiveMap.parseHostPort('192.168.1.10:7777');
check('explicit IP:Port is honoured',
  withPort && withPort.host === '192.168.1.10' && withPort.port === 7777, JSON.stringify(withPort));
check('garbage input is rejected', LiveMap.parseHostPort('not a host') === null, '');

// ---------------------------------------------------------------------------
// 2/3. Local port scan + green state
// ---------------------------------------------------------------------------
LiveMap.init();
await sleep(30);   // let the meta fetch resolve

// The scan is asynchronous, so poll for the expected state instead of relying
// on a fixed sleep. A fixed delay made this test flaky on a loaded machine
// (the C++ suite compiling in parallel pushed the resolution past the window).
async function waitFor(predicate, timeoutMs = 4000) {
  const deadline = Date.now() + timeoutMs;
  while (Date.now() < deadline) {
    if (predicate()) return true;
    await sleep(10);
  }
  return predicate();
}

// Real user flow: the map tab is opened (setActive) -> the local ports are
// scanned automatically -> the reachable one turns green.
LiveMap.setActive(true);
await waitFor(() => elements.get('mapSrvLocal').classList.contains('online'));

let scanned = directoryCalls.filter((c) => c.startsWith('127.0.0.1:'));
check('both local ports were probed', scanned.includes('127.0.0.1:24699') && scanned.includes('127.0.0.1:7777'),
  scanned.join(', '));

const localTab = elements.get('mapSrvLocal');
check('the reachable local server is flagged .online (green)', localTab.classList.contains('online'), '');
const localCount = elements.get('mapSrvLocalCount');
check('the local tab shows the discovered port', /:7777/.test(localCount.textContent), localCount.textContent);
check('the offline Europe 1 tab is NOT flagged green',
  !elements.get('mapSrvEurope1').classList.contains('online'), '');

// Explicitly picking the local tab re-scans both ports as well.
directoryCalls.length = 0;
LiveMap.selectServer('local');
await waitFor(() => elements.get('mapSrvLocal').classList.contains('online'));
scanned = directoryCalls.filter((c) => c.startsWith('127.0.0.1:'));
check('selecting the local tab re-probes both local ports',
  scanned.includes('127.0.0.1:24699') && scanned.includes('127.0.0.1:7777'), scanned.join(', '));
check('the local tab stays green after the explicit selection',
  localTab.classList.contains('online'), '');

// ---------------------------------------------------------------------------
// 4. Custom IP:Port triggers an immediate 0x17 pull
// ---------------------------------------------------------------------------
directoryCalls.length = 0;
const okConnect = await LiveMap.connectCustomServer('10.0.0.5:24699');
check('connectCustomServer() accepted the custom address', okConnect === true, '');
check('the custom address was pulled immediately (0x17)',
  directoryCalls.includes('10.0.0.5:24699'), directoryCalls.join(', '));
check('the custom address is persisted for the next session',
  globalThis.localStorage.getItem('trmp_map_custom_addr') === '10.0.0.5:24699',
  String(globalThis.localStorage.getItem('trmp_map_custom_addr')));
check('a bare IP is normalised to host:24699 in the input',
  elements.get('mapCustomHostInput').value === '10.0.0.5:24699',
  elements.get('mapCustomHostInput').value);

// ---------------------------------------------------------------------------
// 5. Cities flagged backed=false are not painted
// ---------------------------------------------------------------------------
arcCalls.length = 0;
LiveMap.setActive(true);
await sleep(40);
arcCalls.length = 0;
LiveMap.refreshLabels();
const cityDots = arcCalls.filter((a) => Math.abs(a.r - 2.8) < 0.01 || Math.abs(a.r - 2.1) < 0.01);
check('exactly one city dot painted (the backed one)', cityDots.length === 1,
  `${cityDots.length} dot(s) painted`);

// ---------------------------------------------------------------------------
// 6. No animation loop
// ---------------------------------------------------------------------------
check('no requestAnimationFrame was ever scheduled', rafCount === 0, `${rafCount} scheduled`);

console.log('\n' + '='.repeat(70));
console.log(failures === 0
  ? `RESULT: ALL ${checks} CHECKS PASSED`
  : `RESULT: ${failures}/${checks} CHECKS FAILED`);
console.log('='.repeat(70));
process.exit(failures === 0 ? 0 : 1);
