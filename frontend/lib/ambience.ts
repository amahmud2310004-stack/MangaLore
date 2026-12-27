/**
 * Non-distracting adaptive background ambience engine (Web Audio API).
 *
 * Generates warm, low-passed environmental textures tailored to each panel's scene:
 *   battle_tension | crowd_arena | wind_outdoor | rain_night |
 *   ominous_dark   | emotional_calm | quiet_indoor
 *
 * Key design choices so it NEVER distracts from dialogue:
 * - Warm low-pass rolloff keeps speech intelligibility bands (1.2kHz–4kHz) crystal clear.
 * - Automatic voice ducking (`setSpeaking(true)` smoothly lowers ambience to 42% while a
 *   character speaks, then gently swells back during panel beats).
 * - Smooth 1.2s crossfades between environments and clean fade-out on pause.
 */

import { getAudioContext } from "./sfx";

export type AmbienceScene =
  | "battle_tension"
  | "crowd_arena"
  | "wind_outdoor"
  | "rain_night"
  | "ominous_dark"
  | "emotional_calm"
  | "quiet_indoor";

interface ActiveLayer {
  scene: AmbienceScene;
  gain: GainNode;
  stop: () => void;
}

function makeLoopingPinkNoise(c: AudioContext, seconds = 6): AudioBuffer {
  const len = Math.floor(c.sampleRate * seconds);
  const buf = c.createBuffer(1, len, c.sampleRate);
  const d = buf.getChannelData(0);
  let b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
  for (let i = 0; i < len; i++) {
    const w = Math.random() * 2 - 1;
    b0 = 0.99886 * b0 + w * 0.0555179;
    b1 = 0.99332 * b1 + w * 0.0750759;
    b2 = 0.96900 * b2 + w * 0.1538520;
    b3 = 0.86650 * b3 + w * 0.3104856;
    b4 = 0.55000 * b4 + w * 0.5329522;
    b5 = -0.7616 * b5 - w * 0.0168980;
    d[i] = (b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362) * 0.11;
    b6 = w * 0.115926;
  }
  // Crossfade loop seam so playback loops seamlessly with zero click
  const fade = Math.min(4096, len >> 3);
  for (let i = 0; i < fade; i++) {
    const t = i / fade;
    d[i] = d[i] * t + d[len - fade + i] * (1 - t);
  }
  return buf;
}

class AmbienceEngine {
  private master: GainNode | null = null;
  private duck: GainNode | null = null;
  private current: ActiveLayer | null = null;
  private pinkBuf: AudioBuffer | null = null;
  private enabled = true;
  private volume = 0.22; // gentle, non-distracting default
  private active = false;
  private speaking = false;

  private ensureGraph(): AudioContext | null {
    if (typeof window === "undefined") return null;
    try {
      const c = getAudioContext();
      if (!this.master || !this.duck) {
        this.duck = c.createGain();
        this.duck.gain.value = 1;
        this.master = c.createGain();
        this.master.gain.value = 0;
        this.duck.connect(this.master).connect(c.destination);
      }
      if (!this.pinkBuf) this.pinkBuf = makeLoopingPinkNoise(c, 6);
      return c;
    } catch {
      return null;
    }
  }

  private buildLayer(c: AudioContext, scene: AmbienceScene): ActiveLayer {
    const gain = c.createGain();
    gain.gain.value = 0.0001;
    gain.connect(this.duck!);

    const stops: (() => void)[] = [];
    const addNoise = (type: BiquadFilterType, freq: number, q: number, level: number, lfoRate = 0, lfoDepth = 0) => {
      const src = c.createBufferSource();
      src.buffer = this.pinkBuf!;
      src.loop = true;
      const filt = c.createBiquadFilter();
      filt.type = type;
      filt.frequency.value = freq;
      filt.Q.value = q;
      const g = c.createGain();
      g.gain.value = level;
      src.connect(filt).connect(g).connect(gain);
      src.start();
      stops.push(() => {
        try { src.stop(); } catch { /* ignore */ }
      });
      if (lfoRate > 0 && lfoDepth > 0) {
        const lfo = c.createOscillator();
        const lg = c.createGain();
        lfo.frequency.value = lfoRate;
        lg.gain.value = lfoDepth;
        lfo.connect(lg).connect(filt.frequency);
        lfo.start();
        stops.push(() => {
          try { lfo.stop(); } catch { /* ignore */ }
        });
      }
    };

    const addPad = (freq: number, oscType: OscillatorType, level: number, lpFreq = 500) => {
      const osc = c.createOscillator();
      osc.type = oscType;
      osc.frequency.value = freq;
      const lp = c.createBiquadFilter();
      lp.type = "lowpass";
      lp.frequency.value = lpFreq;
      const g = c.createGain();
      g.gain.value = level;
      osc.connect(lp).connect(g).connect(gain);
      osc.start();
      stops.push(() => {
        try { osc.stop(); } catch { /* ignore */ }
      });
    };

    switch (scene) {
      case "battle_tension":
        // Shonen anime standoff underscore: warm low D2-A2 cello fifth + distant battlefield air
        addPad(73.42, "sine", 0.2, 190);
        addPad(110.0, "triangle", 0.055, 240);
        addPad(146.83, "sine", 0.04, 280);
        addNoise("bandpass", 310, 1.0, 0.16, 0.16, 95);
        break;
      case "crowd_arena":
        // Warm stadium murmur + subtle heroic D-major fifth glow
        addNoise("bandpass", 440, 1.2, 0.22, 0.2, 75);
        addPad(146.83, "sine", 0.06, 260);
        addPad(220.0, "sine", 0.04, 300);
        break;
      case "wind_outdoor":
        // Open-sky breeze + airy Japanese pentatonic shimmer (D-A)
        addNoise("bandpass", 360, 1.3, 0.22, 0.12, 120);
        addPad(146.83, "sine", 0.05, 260);
        break;
      case "rain_night":
        // Warm rain + soft melancholic D-minor pad
        addNoise("bandpass", 1050, 0.6, 0.15, 0.1, 140);
        addPad(146.83, "sine", 0.07, 260);
        addPad(174.61, "sine", 0.04, 300);
        break;
      case "ominous_dark":
        // Deep suspense drone (minor second tension far below speech range)
        addPad(55.0, "sine", 0.22, 150);
        addPad(58.27, "sine", 0.06, 160);
        addNoise("lowpass", 180, 1.0, 0.16, 0.08, 40);
        break;
      case "emotional_calm":
        // Classic anime climax emotional pad (warm D-A-F# low-passed sustain)
        addPad(146.83, "sine", 0.11, 300);
        addPad(220.0, "sine", 0.075, 340);
        addPad(293.66, "sine", 0.045, 380);
        addPad(369.99, "sine", 0.025, 420);
        break;
      case "quiet_indoor":
      default:
        // Whisper-soft warm studio room tone
        addNoise("lowpass", 220, 0.7, 0.1);
        addPad(146.83, "sine", 0.04, 220);
        break;
    }

    return {
      scene,
      gain,
      stop: () => {
        stops.forEach((fn) => fn());
        gain.disconnect();
      },
    };
  }

  private applyMasterGain(rampSec = 0.4) {
    if (!this.master) return;
    const c = getAudioContext();
    const now = c.currentTime;
    const target = this.active && this.enabled ? this.volume * 0.45 : 0;
    this.master.gain.cancelScheduledValues(now);
    this.master.gain.setValueAtTime(this.master.gain.value, now);
    this.master.gain.linearRampToValueAtTime(target, now + rampSec);
  }

  setConfig(enabled: boolean, volume: number) {
    this.enabled = enabled;
    this.volume = Math.max(0, Math.min(1, volume));
    this.applyMasterGain(0.25);
  }

  setSpeaking(isSpeaking: boolean) {
    this.speaking = isSpeaking;
    if (!this.duck) return;
    const c = getAudioContext();
    const now = c.currentTime;
    // Duck ambience gently to 42% while a character speaks so speech is crystal clear
    const target = isSpeaking ? 0.42 : 1.0;
    this.duck.gain.cancelScheduledValues(now);
    this.duck.gain.setValueAtTime(this.duck.gain.value, now);
    this.duck.gain.linearRampToValueAtTime(target, now + (isSpeaking ? 0.1 : 0.3));
  }

  setScene(rawScene: string | undefined) {
    const valid: AmbienceScene[] = [
      "battle_tension",
      "crowd_arena",
      "wind_outdoor",
      "rain_night",
      "ominous_dark",
      "emotional_calm",
      "quiet_indoor",
    ];
    const scene: AmbienceScene = valid.includes(rawScene as AmbienceScene)
      ? (rawScene as AmbienceScene)
      : "quiet_indoor";

    this.active = true;
    const c = this.ensureGraph();
    if (!c) return;
    this.applyMasterGain(0.5);

    if (this.current?.scene === scene) return;

    const now = c.currentTime;
    const prev = this.current;
    if (prev) {
      prev.gain.gain.cancelScheduledValues(now);
      prev.gain.gain.setValueAtTime(prev.gain.gain.value, now);
      prev.gain.gain.linearRampToValueAtTime(0.0001, now + 1.1);
      setTimeout(() => prev.stop(), 1250);
    }

    const next = this.buildLayer(c, scene);
    next.gain.gain.setValueAtTime(0.0001, now);
    next.gain.gain.linearRampToValueAtTime(1.0, now + 1.1);
    this.current = next;
  }

  stop() {
    this.active = false;
    this.speaking = false;
    this.applyMasterGain(0.4);
  }
}

export const ambienceEngine = new AmbienceEngine();

export const AMBIENCE_LABELS: Record<string, string> = {
  battle_tension: "⚔ Battle",
  crowd_arena: "🏟 Arena Crowd",
  wind_outdoor: "🌬 Outdoor Wind",
  rain_night: "🌧 Rain",
  ominous_dark: "🌙 Suspense",
  emotional_calm: "✨ Emotional",
  quiet_indoor: "🏠 Calm Room",
};
