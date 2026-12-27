/**
 * Anime-theme procedural Web Audio SFX engine (with stereo hall convolution reverb
 * and warm soft-clip saturation so impacts, sword clashes, magic bursts, and taiko
 * hits sound like modern anime sound design rather than dry synth beeps).
 */

let sharedCtx: AudioContext | null = null;
let sharedReverb: ConvolverNode | null = null;
let sharedLimiter: WaveShaperNode | null = null;

export function getAudioContext(): AudioContext {
  if (!sharedCtx) {
    const Ctor =
      window.AudioContext || (window as unknown as { webkitAudioContext: typeof AudioContext }).webkitAudioContext;
    sharedCtx = new Ctor();
  }
  if (sharedCtx.state === "suspended") void sharedCtx.resume();
  return sharedCtx;
}

/** Build a smooth stereo hall impulse response (~1.0s exponential decay) for cinematic depth. */
function getReverbBus(c: AudioContext): { dry: AudioNode; wet: AudioNode } {
  if (!sharedLimiter) {
    sharedLimiter = c.createWaveShaper();
    const n = 2048;
    const curve = new Float32Array(n);
    for (let i = 0; i < n; i++) {
      const x = (i * 2) / n - 1;
      curve[i] = Math.tanh(x * 1.45);
    }
    sharedLimiter.curve = curve;
    sharedLimiter.oversample = "2x";
    sharedLimiter.connect(c.destination);
  }
  if (!sharedReverb) {
    const dur = 1.05;
    const len = Math.floor(c.sampleRate * dur);
    const ir = c.createBuffer(2, len, c.sampleRate);
    for (let ch = 0; ch < 2; ch++) {
      const d = ir.getChannelData(ch);
      for (let i = 0; i < len; i++) {
        const env = Math.pow(1 - i / len, 2.8);
        // Gentle low-pass smoothing on the impulse tail for warm anime studio hall acoustics
        const n = (Math.random() * 2 - 1) * env;
        d[i] = i > 0 ? d[i - 1] * 0.55 + n * 0.45 : n;
      }
    }
    sharedReverb = c.createConvolver();
    sharedReverb.buffer = ir;
    const wetGain = c.createGain();
    wetGain.gain.value = 0.34;
    sharedReverb.connect(wetGain).connect(sharedLimiter);
  }
  return { dry: sharedLimiter, wet: sharedReverb };
}

function noiseBuffer(c: AudioContext, seconds: number, pink = false): AudioBuffer {
  const len = Math.max(1, Math.ceil(c.sampleRate * seconds));
  const buf = c.createBuffer(1, len, c.sampleRate);
  const d = buf.getChannelData(0);
  if (!pink) {
    for (let i = 0; i < len; i++) d[i] = Math.random() * 2 - 1;
    return buf;
  }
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
  return buf;
}

function filteredNoise(
  c: AudioContext,
  out: AudioNode,
  t: number,
  dur: number,
  freq: number,
  type: BiquadFilterType,
  gain: number,
  q = 1.0,
  pink = true,
  attack = 0.006,
) {
  const src = c.createBufferSource();
  src.buffer = noiseBuffer(c, dur, pink);
  const f = c.createBiquadFilter();
  f.type = type;
  f.frequency.value = freq;
  f.Q.value = q;
  const g = c.createGain();
  g.gain.setValueAtTime(0.0001, t);
  g.gain.linearRampToValueAtTime(Math.max(0.0002, gain), t + attack);
  g.gain.exponentialRampToValueAtTime(0.0006, t + dur);
  src.connect(f).connect(g).connect(out);
  src.start(t);
  src.stop(t + dur + 0.02);
}

function envTone(
  c: AudioContext,
  out: AudioNode,
  t: number,
  dur: number,
  f0: number,
  f1: number,
  type: OscillatorType,
  gain: number,
  attack = 0.005,
) {
  const o = c.createOscillator();
  o.type = type;
  o.frequency.setValueAtTime(f0, t);
  o.frequency.exponentialRampToValueAtTime(Math.max(20, f1), t + dur);
  const g = c.createGain();
  g.gain.setValueAtTime(0.0001, t);
  g.gain.linearRampToValueAtTime(Math.max(0.0002, gain), t + attack);
  g.gain.exponentialRampToValueAtTime(0.0006, t + dur);
  o.connect(g).connect(out);
  o.start(t);
  o.stop(t + dur + 0.02);
}

type Synth = (c: AudioContext, out: AudioNode, t: number) => number;

const BANK: [RegExp, Synth][] = [
  // 1. Anime Katana / Sword Clash (razor steel snap + high metallic shimmer ring + slice air)
  [/sword|blade|slash|kree|kiin|shakin|zuba|clash|clang/, (c, o, t) => {
    // Crisp high-frequency steel ping partials (authentic katana harmonic ratios)
    for (const [f0, f1, g, d] of [
      [2780, 2720, 0.22, 0.48],
      [4190, 4110, 0.16, 0.42],
      [6240, 5980, 0.11, 0.34],
      [1120, 980, 0.18, 0.24],
    ] as [number, number, number, number][]) {
      envTone(c, o, t, d, f0, f1, "sine", g, 0.002);
    }
    // Sharp metallic spark burst + quick blade swoosh
    filteredNoise(c, o, t, 0.09, 5400, "highpass", 0.38, 1.8, false, 0.002);
    filteredNoise(c, o, t, 0.2, 2400, "bandpass", 0.32, 2.4, true, 0.01);
    envTone(c, o, t, 0.12, 260, 88, "sine", 0.35, 0.003);
    return 0.45;
  }],

  // 2. Shonen Anime Bass-Drop Explosion (clean saturated sub-drop + warm low bloom + debris)
  [/explo|kaboom|boom|blam|dogoon|dozuun/, (c, o, t) => {
    // Signature modern anime impact-frame sub-bass drop
    envTone(c, o, t, 0.72, 96, 24, "sine", 0.95, 0.004);
    envTone(c, o, t, 0.32, 160, 44, "triangle", 0.42, 0.003);
    // Warm compressed rumble (no harsh static)
    filteredNoise(c, o, t, 0.78, 320, "lowpass", 0.85, 0.9, true, 0.012);
    filteredNoise(c, o, t + 0.05, 0.38, 1400, "bandpass", 0.22, 1.6, true, 0.02);
    return 0.76;
  }],

  // 3. Anime Heavy Punch / Impact (tight Taiko-style punch + snappy strike)
  [/heavy_impact|impact|punch|hit|crash|slam|thud|whud|bang|smash|dak|clonk|grunch|baki|doka/, (c, o, t) => {
    envTone(c, o, t, 0.26, 155, 38, "sine", 0.9, 0.003);
    envTone(c, o, t, 0.12, 290, 95, "triangle", 0.35, 0.002);
    filteredNoise(c, o, t, 0.16, 750, "lowpass", 0.62, 1.1, true, 0.003);
    filteredNoise(c, o, t, 0.05, 2800, "bandpass", 0.28, 2.0, false, 0.002);
    return 0.32;
  }],

  // 4. Anime Mana / Magic Aura Surge (ethereal pentatonic chord bloom + crystal sparkle)
  [/magic|energy|lightning|spark|zap|zzt|krak|vwoom|biribiri|bachi/, (c, o, t) => {
    // D5 - A5 - E6 shimmering anime magic chord
    envTone(c, o, t, 0.58, 587.3, 622.2, "sine", 0.18, 0.04);
    envTone(c, o, t + 0.03, 0.55, 880.0, 932.3, "sine", 0.14, 0.04);
    envTone(c, o, t + 0.06, 0.5, 1318.5, 1396.9, "triangle", 0.09, 0.05);
    envTone(c, o, t, 0.46, 146.8, 164.8, "sine", 0.25, 0.03);
    filteredNoise(c, o, t + 0.02, 0.35, 4200, "bandpass", 0.18, 3.0, true, 0.04);
    return 0.55;
  }],

  // 5. Anime Flash-Step / Shunpo Wind Whoosh (crisp, fast air whip)
  [/wind|whoosh|swoosh|rustle|swish|zoom|dash|hyu|hwoo|shree|zwah|fire/, (c, o, t) => {
    const src = c.createBufferSource();
    src.buffer = noiseBuffer(c, 0.38, true);
    const f = c.createBiquadFilter();
    f.type = "bandpass";
    f.Q.value = 1.6;
    f.frequency.setValueAtTime(240, t);
    f.frequency.exponentialRampToValueAtTime(1650, t + 0.13);
    f.frequency.exponentialRampToValueAtTime(280, t + 0.36);
    const g = c.createGain();
    g.gain.setValueAtTime(0.0001, t);
    g.gain.linearRampToValueAtTime(0.75, t + 0.08);
    g.gain.exponentialRampToValueAtTime(0.0008, t + 0.37);
    src.connect(f).connect(g).connect(o);
    src.start(t);
    src.stop(t + 0.39);
    return 0.38;
  }],

  // 6. Anime O-Daiko War Drum Reveal (authentic Japanese dramatic reveal "DON!")
  [/menacing|rumble|gogogo|zun|dodo/, (c, o, t) => {
    envTone(c, o, t, 0.75, 86, 36, "sine", 0.85, 0.005);
    envTone(c, o, t, 0.35, 148, 72, "triangle", 0.28, 0.004);
    filteredNoise(c, o, t, 0.22, 260, "lowpass", 0.45, 1.0, true, 0.005);
    return 0.62;
  }],

  // 7. Anime Stadium / Arena Crowd Cheer (soft distant warm reverb-washed swell)
  [/crowd|cheer|roar|yaaa|waaa/, (c, o, t) => {
    const dur = 0.85;
    for (const [freq, q, amp] of [
      [480, 1.8, 0.36],
      [960, 2.5, 0.24],
      [1650, 3.2, 0.12],
    ] as [number, number, number][]) {
      const src = c.createBufferSource();
      src.buffer = noiseBuffer(c, dur, true);
      const f = c.createBiquadFilter();
      f.type = "bandpass";
      f.frequency.setValueAtTime(freq * 0.88, t);
      f.frequency.linearRampToValueAtTime(freq * 1.12, t + 0.35);
      f.frequency.linearRampToValueAtTime(freq * 0.94, t + dur);
      f.Q.value = q;
      const g = c.createGain();
      g.gain.setValueAtTime(0.0001, t);
      g.gain.linearRampToValueAtTime(amp, t + 0.22);
      g.gain.exponentialRampToValueAtTime(0.0008, t + dur);
      src.connect(f).connect(g).connect(o);
      src.start(t);
      src.stop(t + dur + 0.02);
    }
    return 0.72;
  }],

  // 8. Crystalline Shatter / Fracture
  [/shatter|glass|krikk|crack|snap/, (c, o, t) => {
    for (let i = 0; i < 5; i++) {
      const off = i * 0.036;
      envTone(c, o, t + off, 0.14, 2400 + ((i * 811) % 2600), 1700, "sine", 0.16, 0.002);
      filteredNoise(c, o, t + off, 0.05, 5000, "highpass", 0.22, 1.8, false, 0.002);
    }
    return 0.36;
  }],

  // 9. Footsteps
  [/foot|step|walk|run/, (c, o, t) => {
    for (let i = 0; i < 3; i++) filteredNoise(c, o, t + i * 0.16, 0.08, 220, "lowpass", 0.65, 1.0, true, 0.003);
    return 0.52;
  }],

  // 10. Heartbeat (dramatic anime lub-dub)
  [/heart|pulse|thump|ba-?dump|doki/, (c, o, t) => {
    envTone(c, o, t, 0.14, 68, 38, "sine", 0.82, 0.008);
    envTone(c, o, t + 0.17, 0.14, 58, 34, "sine", 0.62, 0.008);
    return 0.42;
  }],

  // 11. Door creak
  [/door|creak|gii|hinge/, (c, o, t) => {
    const osc = c.createOscillator();
    osc.type = "triangle";
    osc.frequency.setValueAtTime(165, t);
    osc.frequency.linearRampToValueAtTime(245, t + 0.32);
    osc.frequency.linearRampToValueAtTime(185, t + 0.58);
    const bp = c.createBiquadFilter();
    bp.type = "bandpass";
    bp.frequency.value = 820;
    bp.Q.value = 6;
    const g = c.createGain();
    g.gain.setValueAtTime(0.0001, t);
    g.gain.linearRampToValueAtTime(0.32, t + 0.07);
    g.gain.exponentialRampToValueAtTime(0.0008, t + 0.6);
    osc.connect(bp).connect(g).connect(o);
    osc.start(t);
    osc.stop(t + 0.62);
    return 0.58;
  }],

  // 12. Rain
  [/rain|drizzle|storm/, (c, o, t) => {
    filteredNoise(c, o, t, 0.75, 2200, "bandpass", 0.22, 0.8, true, 0.05);
    return 0.72;
  }],

  // 13. Anime School / Temple Bell
  [/bell|ding|chime|phone|ring/, (c, o, t) => {
    envTone(c, o, t, 0.85, 880, 876, "sine", 0.32, 0.004);
    envTone(c, o, t, 0.75, 1320, 1316, "sine", 0.14, 0.004);
    return 0.62;
  }],

  // 14. Gasp / sharp breath
  [/gasp|breath|sigh/, (c, o, t) => {
    filteredNoise(c, o, t, 0.24, 1350, "bandpass", 0.28, 1.5, true, 0.02);
    return 0.26;
  }],
];

/** Play an anime-styled SFX cue routed through warm hall reverb + soft limiter. */
export function playSfx(cue: string | null | undefined, volume = 0.24): Promise<void> {
  if (!cue || typeof window === "undefined") return Promise.resolve();
  const key = cue.toLowerCase();
  const synth = BANK.find(([re]) => re.test(key))?.[1];
  if (!synth) return Promise.resolve();
  try {
    const c = getAudioContext();
    const { dry, wet } = getReverbBus(c);
    const bus = c.createGain();
    bus.gain.value = volume;
    bus.connect(dry);
    bus.connect(wet);
    const dur = synth(c, bus, c.currentTime + 0.008);
    return new Promise((r) => setTimeout(r, dur * 1000));
  } catch {
    return Promise.resolve();
  }
}
