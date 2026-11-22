// TruckRoadMP — Studio UI SoundFX Controller (v0.3.15)
// Real CC0 studio WAV samples (Kenney Interface Sounds) decoded into WebAudio AudioBuffers.
// Lazy-initialized on first user interaction; suspends cleanly in Zero-Load hideForGame mode.
(function () {
  const SOUND_PATHS = {
    hover: 'assets/sounds/ui_hover.wav',
    click: 'assets/sounds/ui_click.wav',
    confirm: 'assets/sounds/ui_confirm.wav',
    error: 'assets/sounds/ui_error.wav',
    switch: 'assets/sounds/ui_switch.wav'
  };

  const RELATIVE_GAINS = {
    hover: 0.45,
    click: 0.85,
    confirm: 1.0,
    error: 0.90,
    switch: 0.70
  };

  class SoundFX {
    constructor() {
      this.enabled = true;
      this.volume = 0.30;
      this.suspended = false;
      this.ctx = null;
      this.buffers = Object.create(null);
      this.loadingPromise = null;
      this.userInteracted = false;
      this.hoverThrottleMs = 55;
      this._lastHoverAt = 0;
      this._activeFallbackAudio = new Set();
      this.soundPaths = { ...SOUND_PATHS };

      this._bindFirstInteraction();
    }

    _bindFirstInteraction() {
      const onFirstGesture = () => {
        this.userInteracted = true;
        if (this.enabled && !this.suspended) {
          this.ensureInit();
        }
        window.removeEventListener('pointerdown', onFirstGesture, true);
        window.removeEventListener('keydown', onFirstGesture, true);
      };
      window.addEventListener('pointerdown', onFirstGesture, { capture: true, passive: true });
      window.addEventListener('keydown', onFirstGesture, { capture: true, passive: true });
    }

    setEnabled(bool) {
      this.enabled = Boolean(bool);
      if (!this.enabled && this.ctx && this.ctx.state === 'running') {
        this.ctx.suspend().catch(() => {});
      }
    }

    isEnabled() {
      return Boolean(this.enabled);
    }

    setVolume(value) {
      const n = Number(value);
      if (!Number.isFinite(n)) return;
      this.volume = Math.min(1, Math.max(0, n));
    }

    getVolume() {
      return this.volume;
    }

    suspend() {
      this.setSuspended(true);
    }

    setSuspended(bool) {
      this.suspended = Boolean(bool);
      if (this.suspended) {
        if (this.ctx && this.ctx.state !== 'closed' && this.ctx.state !== 'suspended') {
          this.ctx.suspend().catch(() => {});
        }
        this._activeFallbackAudio.forEach((audioEl) => {
          try {
            audioEl.pause();
            audioEl.currentTime = 0;
          } catch (_) {}
        });
        this._activeFallbackAudio.clear();
      }
    }

    ensureInit() {
      if (this.suspended) return false;
      if (!this.ctx) {
        try {
          const AudioCtx = window.AudioContext || window.webkitAudioContext;
          if (AudioCtx) {
            this.ctx = new AudioCtx();
          }
        } catch (_) {
          this.ctx = null;
        }
      }
      if (this.ctx && !this.loadingPromise) {
        this.loadingPromise = this.preloadAll();
      }
      return Boolean(this.ctx);
    }

    async preloadAll() {
      if (!this.ctx) return;
      const entries = Object.entries(this.soundPaths);
      await Promise.all(
        entries.map(async ([key, path]) => {
          if (this.buffers[key]) return;
          try {
            const resp = await fetch(path);
            if (!resp.ok) return;
            const arrayBuf = await resp.arrayBuffer();
            if (!this.ctx || this.ctx.state === 'closed') return;
            const decoded = await this.ctx.decodeAudioData(arrayBuf.slice(0));
            this.buffers[key] = decoded;
          } catch (_) {
            // HTMLAudioElement fallback handles playback if WebAudio decode/fetch is unavailable
          }
        })
      );
    }

    _playFallback(key, gainValue) {
      const path = this.soundPaths[key];
      if (!path) return false;
      try {
        const audio = new Audio(path);
        audio.volume = Math.min(1, Math.max(0, gainValue));
        this._activeFallbackAudio.add(audio);
        const cleanup = () => {
          this._activeFallbackAudio.delete(audio);
        };
        audio.addEventListener('ended', cleanup, { once: true });
        audio.addEventListener('error', cleanup, { once: true });
        const playPromise = audio.play();
        if (playPromise && typeof playPromise.catch === 'function') {
          playPromise.catch(cleanup);
        }
        return true;
      } catch (_) {
        return false;
      }
    }

    _playSound(key, relativeGain) {
      if (!this.enabled || this.suspended) return false;
      const master = this.volume;
      if (!Number.isFinite(master) || master <= 0.0001) return false;

      const effectiveGain = Math.min(1, Math.max(0, master * relativeGain));
      if (effectiveGain <= 0.0001) return false;

      this.ensureInit();

      if (this.ctx && this.buffers[key]) {
        try {
          if (this.ctx.state === 'suspended') {
            this.ctx.resume().catch(() => {});
          }
          const src = this.ctx.createBufferSource();
          src.buffer = this.buffers[key];
          const gainNode = this.ctx.createGain();
          gainNode.gain.setValueAtTime(effectiveGain, this.ctx.currentTime);
          src.connect(gainNode);
          gainNode.connect(this.ctx.destination);
          src.start(0);
          return true;
        } catch (_) {
          // Fall through to HTMLAudioElement fallback
        }
      }

      return this._playFallback(key, effectiveGain);
    }

    playHover() {
      if (!this.enabled || this.suspended) return false;
      // Avoid triggering autoplay errors before first user gesture
      if (!this.userInteracted && !this.ctx) return false;
      const now = typeof performance !== 'undefined' ? performance.now() : Date.now();
      if (now - this._lastHoverAt < this.hoverThrottleMs) return false;
      this._lastHoverAt = now;
      return this._playSound('hover', RELATIVE_GAINS.hover);
    }

    playClick() {
      this.userInteracted = true;
      return this._playSound('click', RELATIVE_GAINS.click);
    }

    playConfirm() {
      this.userInteracted = true;
      return this._playSound('confirm', RELATIVE_GAINS.confirm);
    }

    playError() {
      return this._playSound('error', RELATIVE_GAINS.error);
    }

    playSwitch() {
      this.userInteracted = true;
      return this._playSound('switch', RELATIVE_GAINS.switch);
    }

    playStart() {
      return this.playConfirm();
    }
  }

  window.soundFX = new SoundFX();
})();
