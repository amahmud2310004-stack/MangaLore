/** Speech output: low-latency silence-trimmed Web Audio buffer playback + Web Speech fallback. */

import { getAudioContext } from "./sfx";

export interface SpeakHandle {
  done: Promise<void>;
  cancel: () => void;
}

type Progress = (fraction: number) => void;

export interface DecodedClip {
  buffer: AudioBuffer;
  startSec: number;
  endSec: number;
}

/**
 * Scan PCM samples (<1ms) to trim baked-in leading/trailing silence from neural TTS MP3s
 * (edge-tts typically adds ~100ms leading and ~400–550ms trailing silence per clip).
 * Trimming eliminates the sluggish dead air between speaker & panel transitions!
 */
export function trimSilence(buffer: AudioBuffer, threshold = 0.012): DecodedClip {
  const sr = buffer.sampleRate;
  const ch = buffer.getChannelData(0);
  const n = ch.length;
  const step = Math.max(1, Math.floor(sr / 1000)); // 1ms stride

  let first = 0;
  for (let i = 0; i < n; i += step) {
    if (Math.abs(ch[i]) >= threshold) {
      first = i;
      break;
    }
  }
  let last = n - 1;
  for (let i = n - 1; i >= first; i -= step) {
    if (Math.abs(ch[i]) >= threshold) {
      last = i;
      break;
    }
  }

  const padLead = Math.floor(0.015 * sr); // crisp 15ms attack cushion
  const padTrail = Math.floor(0.035 * sr); // natural 35ms release tail
  const startSec = Math.max(0, (first - padLead) / sr);
  const endSec = Math.min(buffer.duration, (last + padTrail) / sr);
  if (endSec - startSec < 0.06) {
    return { buffer, startSec: 0, endSec: buffer.duration };
  }
  return { buffer, startSec, endSec };
}

/** Fetch & decode a server TTS URL into a silence-trimmed AudioBuffer in RAM. */
export async function fetchDecodedClip(url: string): Promise<DecodedClip> {
  const res = await fetch(url);
  if (!res.ok) throw new Error(`HTTP ${res.status}`);
  const arr = await res.arrayBuffer();
  const ctx = getAudioContext();
  const buffer = await ctx.decodeAudioData(arr);
  return trimSilence(buffer);
}

/** Play a pre-decoded, silence-trimmed AudioBuffer with sample-accurate <2ms startup. */
export function playDecodedClip(clip: DecodedClip, speed: number, onProgress?: Progress): SpeakHandle {
  const ctx = getAudioContext();
  const src = ctx.createBufferSource();
  src.buffer = clip.buffer;
  src.playbackRate.value = speed;
  src.connect(ctx.destination);

  const playDur = Math.max(0.05, clip.endSec - clip.startSec);
  const wallDur = playDur / Math.max(0.25, speed);
  const startedAt = ctx.currentTime;
  let raf = 0;
  let settled = false;
  let resolveDone: () => void = () => {};

  const finish = () => {
    if (settled) return;
    settled = true;
    cancelAnimationFrame(raf);
    onProgress?.(1);
    resolveDone();
  };

  const done = new Promise<void>((resolve) => {
    resolveDone = resolve;
    src.onended = finish;
    const tick = () => {
      if (settled) return;
      const frac = Math.min(1, Math.max(0, (ctx.currentTime - startedAt) / wallDur));
      onProgress?.(frac);
      if (frac < 1) raf = requestAnimationFrame(tick);
    };
    src.start(0, clip.startSec, playDur);
    raf = requestAnimationFrame(tick);
  });

  return {
    done,
    cancel: () => {
      if (settled) return;
      settled = true;
      cancelAnimationFrame(raf);
      try {
        src.onended = null;
        src.stop();
        src.disconnect();
      } catch {
        /* already stopped */
      }
      resolveDone();
    },
  };
}

/** Fallback HTMLAudio player if AudioContext decoding isn't available. */
export function playAudioUrl(url: string, speed: number, onProgress?: Progress): SpeakHandle {
  const audio = new Audio();
  audio.preload = "auto";
  audio.playbackRate = speed;
  let raf = 0;
  let settled = false;
  const done = new Promise<void>((resolve, reject) => {
    const finish = (err?: unknown) => {
      if (settled) return;
      settled = true;
      cancelAnimationFrame(raf);
      if (err) reject(err);
      else {
        onProgress?.(1);
        resolve();
      }
    };
    const tick = () => {
      if (audio.duration && isFinite(audio.duration)) onProgress?.(audio.currentTime / audio.duration);
      raf = requestAnimationFrame(tick);
    };
    audio.onended = () => finish();
    audio.onerror = () => finish(new Error("audio failed to load"));
    audio.onplay = () => {
      raf = requestAnimationFrame(tick);
    };
    audio.src = url;
    audio.play().catch(finish);
    (audio as HTMLAudioElement & { _finish?: () => void })._finish = () => finish();
  });
  return {
    done,
    cancel: () => {
      audio.pause();
      audio.src = "";
      (audio as HTMLAudioElement & { _finish?: () => void })._finish?.();
    },
  };
}

// Keep utterances referenced: Chrome may GC them and never fire `onend`.
const live = new Set<SpeechSynthesisUtterance>();

export function speakBrowser(
  text: string,
  opts: { pitch: number; rate: number; volume: number; voice: SpeechSynthesisVoice | null },
  speed: number,
  onProgress?: Progress,
): SpeakHandle {
  if (typeof window === "undefined" || !("speechSynthesis" in window)) {
    return { done: Promise.resolve(), cancel: () => {} };
  }
  const u = new SpeechSynthesisUtterance(text);
  u.pitch = opts.pitch;
  u.rate = Math.max(0.1, Math.min(10, opts.rate * speed));
  u.volume = opts.volume;
  if (opts.voice) {
    u.voice = opts.voice;
    u.lang = opts.voice.lang;
  }
  live.add(u);
  let settled = false;
  let resolveFn: () => void = () => {};
  const done = new Promise<void>((resolve) => {
    resolveFn = resolve;
    const finish = () => {
      if (settled) return;
      settled = true;
      live.delete(u);
      onProgress?.(1);
      resolve();
    };
    u.onend = finish;
    u.onerror = finish;
    u.onboundary = (e) => onProgress?.(Math.min(1, (e.charIndex + (e.charLength || 1)) / Math.max(1, text.length)));
    const est = (text.length * 80) / u.rate + 1800;
    setTimeout(finish, est);
  });
  window.speechSynthesis.speak(u);
  return {
    done,
    cancel: () => {
      settled = true;
      live.delete(u);
      window.speechSynthesis.cancel();
      resolveFn();
    },
  };
}

const FEMALE_HINT =
  /female|woman|zira|samantha|victoria|karen|moira|tessa|fiona|susan|hazel|aria|jenny|sonia|libby|natasha|emma|michelle|ana\b|clara|maisie|neerja|emily|molly|rosa|yan|google uk english female|serena|allison|ava|kyoko|haruka|nanami/i;
const MALE_HINT =
  /male|man|david|mark|daniel|alex|fred|george|guy|ryan|thomas|james|andrew|brian|christopher|eric|roger|steffan|liam|william|mitchell|connor|sam\b|prabhat|wayne|google uk english male|tom|aaron|arthur|ichiro|otoya|keita/i;

let cachedVoices: SpeechSynthesisVoice[] = [];
export function loadBrowserVoices(): SpeechSynthesisVoice[] {
  if (typeof window === "undefined" || !("speechSynthesis" in window)) return [];
  const v = window.speechSynthesis.getVoices();
  if (v.length) cachedVoices = v;
  return cachedVoices;
}

function strHash(s: string) {
  let h = 0;
  for (let i = 0; i < s.length; i++) h = (h * 31 + s.charCodeAt(i)) | 0;
  return Math.abs(h);
}

/** Deterministic per-character browser voice (same name -> same voice every time). */
export function pickBrowserVoice(name: string, gender: string, lang = "en"): SpeechSynthesisVoice | null {
  const all = loadBrowserVoices().filter((v) => v.lang.toLowerCase().startsWith(lang));
  if (!all.length) return null;
  const female = all.filter((v) => FEMALE_HINT.test(v.name) && !/\bmale\b/i.test(v.name.replace(/female/i, "")));
  const male = all.filter((v) => MALE_HINT.test(v.name) && !FEMALE_HINT.test(v.name));
  const pool = gender === "female" && female.length ? female : gender === "male" && male.length ? male : all;
  return pool[strHash(name) % pool.length];
}

export const sleep = (ms: number) => new Promise<void>((r) => setTimeout(r, ms));
