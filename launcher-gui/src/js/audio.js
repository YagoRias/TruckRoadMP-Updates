// TruckRoadMP — Lazy-Initialized Low-Overhead SoundFX Controller
// Never creates an AudioContext until first click; suspends context cleanly in Zero-Load mode.
class SoundFX {
  constructor() {
    this.enabled = true;
    this.ctx = null;
    this.buffers = {};
    this.loading = false;
    this.soundPaths = {
      click: 'assets/sounds/click.wav',
      airbrake: 'assets/sounds/airbrake.wav',
      ignition: 'assets/sounds/ignition.wav',
      radioStart: 'assets/sounds/radio_start.wav',
      radioEnd: 'assets/sounds/radio_end.wav'
    };
  }

  ensureInit() {
    if (this.ctx) return;
    try {
      const AudioCtx = window.AudioContext || window.webkitAudioContext;
      if (AudioCtx) {
        this.ctx = new AudioCtx();
        this.preloadClick();
      }
    } catch (_) {}
  }

  async preloadClick() {
    if (!this.ctx || this.loading) return;
    this.loading = true;
    try {
      const resp = await fetch(this.soundPaths.click);
      if (resp.ok) {
        const arrayBuf = await resp.arrayBuffer();
        this.buffers.click = await this.ctx.decodeAudioData(arrayBuf);
      }
    } catch (_) {}
  }

  suspend() {
    if (this.ctx && this.ctx.state === 'running') {
      this.ctx.suspend().catch(() => {});
    }
  }

  playBuffer(key, volume = 0.35) {
    if (!this.enabled) return false;
    this.ensureInit();
    if (!this.ctx) return false;
    if (this.ctx.state === 'suspended') {
      this.ctx.resume().catch(() => {});
    }
    const buf = this.buffers[key];
    if (buf) {
      const src = this.ctx.createBufferSource();
      src.buffer = buf;
      const gain = this.ctx.createGain();
      gain.gain.setValueAtTime(volume, this.ctx.currentTime);
      src.connect(gain);
      gain.connect(this.ctx.destination);
      src.start(0);
      return true;
    }
    return false;
  }

  playClick() {
    if (!this.enabled) return;
    if (this.playBuffer('click', 0.32)) return;
    try {
      const a = new Audio(this.soundPaths.click);
      a.volume = 0.32;
      a.play().catch(() => {});
    } catch (_) {}
  }

  playStart() {
    if (!this.enabled) return;
    this.playBuffer('click', 0.22);
  }
}

window.soundFX = new SoundFX();
