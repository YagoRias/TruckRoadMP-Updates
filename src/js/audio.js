// TruckRoadMP - Studio-Grade Authentic Audio Effects Controller
class SoundFX {
    constructor() {
        this.enabled = true;
        this.ctx = null;
        this.buffers = {};
        this.soundPaths = {
            click: 'assets/sounds/click.wav',
            airbrake: 'assets/sounds/airbrake.wav',
            ignition: 'assets/sounds/ignition.wav',
            radioStart: 'assets/sounds/radio_start.wav',
            radioEnd: 'assets/sounds/radio_end.wav'
        };
        this.init();
    }

    init() {
        try {
            const AudioContext = window.AudioContext || window.webkitAudioContext;
            if (AudioContext && !this.ctx) {
                this.ctx = new AudioContext();
            }
            this.preloadSounds();
        } catch (e) {
            console.warn('[Audio] WebAudio context init:', e);
        }
    }

    async preloadSounds() {
        if (!this.ctx) return;
        for (const [key, path] of Object.entries(this.soundPaths)) {
            try {
                const resp = await fetch(path);
                if (resp.ok) {
                    const arrayBuf = await resp.arrayBuffer();
                    this.buffers[key] = await this.ctx.decodeAudioData(arrayBuf);
                }
            } catch (_) {
                // Will use fallback if decode fails
            }
        }
    }

    playBuffer(key, volume = 0.5) {
        if (!this.enabled) return;
        if (!this.ctx) this.init();
        if (this.ctx && this.ctx.state === 'suspended') {
            this.ctx.resume();
        }

        const buf = this.buffers[key];
        if (buf && this.ctx) {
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
        if (this.playBuffer('click', 0.4)) return;

        // Fallback Audio Element
        try {
            const a = new Audio(this.soundPaths.click);
            a.volume = 0.4;
            a.play().catch(() => {});
        } catch (_) {}
    }

    playAirBrake() {
        if (!this.enabled) return;
        if (this.playBuffer('airbrake', 0.65)) return;

        try {
            const a = new Audio(this.soundPaths.airbrake);
            a.volume = 0.65;
            a.play().catch(() => {});
        } catch (_) {}
    }

    // "OYNA" butonu: kisa ve kisisik bir tik sesi (uzun marş sesi kullanilmaz).
    playStart() {
        if (!this.enabled) return;
        if (this.playBuffer('click', 0.22)) return;

        try {
            const a = new Audio(this.soundPaths.click);
            a.volume = 0.22;
            a.play().catch(() => {});
        } catch (_) {}
    }

    playIgnition() {
        if (!this.enabled) return;
        if (this.playBuffer('ignition', 0.75)) return;

        try {
            const a = new Audio(this.soundPaths.ignition);
            a.volume = 0.75;
            a.play().catch(() => {});
        } catch (_) {}
    }

    playRadioBeep(start = true) {
        if (!this.enabled) return;
        const key = start ? 'radioStart' : 'radioEnd';
        if (this.playBuffer(key, 0.6)) return;

        try {
            const a = new Audio(this.soundPaths[key]);
            a.volume = 0.6;
            a.play().catch(() => {});
        } catch (_) {}
    }
}

window.soundFX = new SoundFX();
