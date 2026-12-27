import type { BrowserVoice, ScriptLine } from "./types";

type Family = "fear" | "anger" | "joy" | "sad" | "surprise" | "tender" | "menace" | "calm";

const FAMILY_WORDS: Record<Family, string[]> = {
  fear: ["panicked", "panic", "terrified", "scared", "afraid", "anxious", "nervous", "frightened", "desperate", "worried", "alarmed"],
  anger: ["angry", "furious", "enraged", "irritated", "annoyed", "frustrated", "defiant", "rage", "hostile", "outraged", "exasperated"],
  joy: ["happy", "joyful", "excited", "cheerful", "playful", "teasing", "amused", "delighted", "proud", "triumphant", "hopeful", "laughing"],
  sad: ["sad", "melancholy", "sobbing", "grief", "lonely", "tearful", "regretful", "hurt", "despair", "weary", "tired", "resigned"],
  surprise: ["shocked", "surprised", "astonished", "stunned", "confused", "startled", "bewildered", "curious"],
  tender: ["tender", "loving", "affectionate", "embarrassed", "shy", "flustered", "gentle", "warm", "caring", "relieved"],
  menace: ["ominous", "menacing", "cold", "eerie", "sinister", "smug", "threatening", "mysterious", "sarcastic", "stern", "arrogant"],
  calm: ["neutral", "calm", "deadpan", "serious", "thoughtful", "determined", "matter-of-fact", "focused"],
};

export function emotionFamily(emotion: string): Family {
  const e = emotion.toLowerCase();
  for (const [fam, words] of Object.entries(FAMILY_WORDS) as [Family, string[]][]) {
    if (words.some((w) => e.includes(w))) return fam;
  }
  return "calm";
}

export const FAMILY_STYLE: Record<Family, { chip: string; ring: string; hex: string }> = {
  fear: { chip: "bg-violet-500/20 text-violet-200 border-violet-400/40", ring: "#a78bfa", hex: "#8b5cf6" },
  anger: { chip: "bg-red-500/20 text-red-200 border-red-400/40", ring: "#f87171", hex: "#ef4444" },
  joy: { chip: "bg-amber-500/20 text-amber-200 border-amber-400/40", ring: "#fbbf24", hex: "#f59e0b" },
  sad: { chip: "bg-sky-500/20 text-sky-200 border-sky-400/40", ring: "#38bdf8", hex: "#0ea5e9" },
  surprise: { chip: "bg-cyan-500/20 text-cyan-200 border-cyan-400/40", ring: "#22d3ee", hex: "#06b6d4" },
  tender: { chip: "bg-pink-500/20 text-pink-200 border-pink-400/40", ring: "#f472b6", hex: "#ec4899" },
  menace: { chip: "bg-emerald-500/20 text-emerald-200 border-emerald-400/40", ring: "#34d399", hex: "#10b981" },
  calm: { chip: "bg-slate-500/20 text-slate-200 border-slate-400/40", ring: "#94a3b8", hex: "#64748b" },
};

export const emotionStyle = (emotion: string) => FAMILY_STYLE[emotionFamily(emotion)];

/** Web Speech fallback: modulate the character's base prosody by emotion + intensity. */
export function browserProsody(base: BrowserVoice, line: ScriptLine) {
  const k = Math.max(0, Math.min(1, line.intensity));
  let pitch = base.pitch;
  let rate = base.rate;
  let volume = 1;
  switch (emotionFamily(line.emotion)) {
    case "fear":
      rate += 0.35 * k;
      pitch += 0.2 * k;
      break;
    case "anger":
      rate += 0.15 * k;
      pitch -= 0.1 * k;
      break;
    case "joy":
      rate += 0.12 * k;
      pitch += 0.25 * k;
      break;
    case "sad":
      rate -= 0.25 * k;
      pitch -= 0.15 * k;
      volume = 0.85;
      break;
    case "surprise":
      pitch += 0.3 * k;
      break;
    case "tender":
      rate -= 0.1 * k;
      volume = 0.85;
      break;
    case "menace":
      rate -= 0.15 * k;
      pitch -= 0.2 * k;
      break;
  }
  if (line.type === "thought") {
    volume = Math.min(volume, 0.75);
    rate -= 0.05;
  }
  const d = line.delivery.toLowerCase();
  if (/\b(fast|rapid|quick|hurried|breathless)\b/.test(d)) rate += 0.1;
  if (/\b(slow|measured|drawn|pause)\b/.test(d)) rate -= 0.1;
  if (/\b(whisper|hushed|quiet|soft|muttered)\b/.test(d)) volume = Math.min(volume, 0.6);
  return {
    pitch: clamp(pitch, 0.1, 2),
    rate: clamp(rate, 0.5, 2),
    volume: clamp(volume, 0.1, 1),
  };
}

const clamp = (v: number, lo: number, hi: number) => Math.max(lo, Math.min(hi, v));

export const LINE_TYPE_ICON: Record<string, string> = {
  dialogue: "💬",
  thought: "💭",
  narration: "📜",
  sfx: "💥",
};
