"""Expressive, anime-dub-style neural speech synthesis with manga pronunciation polish.

Engines (in automatic priority order):
  1. ``gemini`` — Gemini 2.5 Flash expressive TTS (when ``GEMINI_API_KEY`` is configured)
  2. ``kokoro`` — Kokoro-82M v1.0 ONNX (100% local CPU, ~0.5s/line, zero network latency,
                  blended expressive anime-dub character voices + studio pronunciation)
  3. ``edge``   — Microsoft Azure Neural Voices via ``edge-tts`` (free cloud fallback)
  4. ``browser``— Client Web Speech API fallback

Includes an anime/manga pronunciation normalizer so terms like "ki", "Asta", "Yuno",
"mana", "Zetten", "Grimoire", "Sensei", "Bankai", etc. are spoken naturally without
altering on-screen subtitle text.
"""
from __future__ import annotations

import asyncio
import hashlib
import io
import logging
import re
import threading
import wave
from pathlib import Path
from typing import Optional

import numpy as np

from config import Settings, get_settings
from models import CastMember, LineType, ScriptLine

log = logging.getLogger(__name__)

KOKORO_DIR = Path(__file__).resolve().parent.parent / "models" / "kokoro"

# Anime/manga phonetic substitutions applied ONLY to spoken TTS input (never changes subtitles)
_ANIME_PRONUNCIATION: list[tuple[re.Pattern, str]] = [
    (re.compile(r"\bki\b", re.I), "kee"),
    (re.compile(r"\bAsta's\b", re.I), "Ahsta's"),
    (re.compile(r"\bAsta\b", re.I), "Ahsta"),
    (re.compile(r"\bYuno's\b", re.I), "Yoono's"),
    (re.compile(r"\bYuno\b", re.I), "Yoono"),
    (re.compile(r"\bZetten\b", re.I), "Zet-ten"),
    (re.compile(r"\bmana\b", re.I), "mahna"),
    (re.compile(r"\bGrimoire\b", re.I), "grim-wahr"),
    (re.compile(r"\bSensei\b", re.I), "sen-say"),
    (re.compile(r"\bSenpai\b", re.I), "sem-pie"),
    (re.compile(r"\bKouhai\b", re.I), "ko-high"),
    (re.compile(r"\bJutsu\b", re.I), "joot-soo"),
    (re.compile(r"\bShinigami\b", re.I), "shee-nee-gah-mee"),
    (re.compile(r"\bBankai\b", re.I), "bahn-kye"),
    (re.compile(r"\bHokage\b", re.I), "ho-kah-gay"),
    (re.compile(r"\bChakra\b", re.I), "chah-krah"),
    (re.compile(r"\bSharingan\b", re.I), "shah-reen-gahn"),
    (re.compile(r"\bKamehameha\b", re.I), "kah-may-hah-may-hah"),
    (re.compile(r"\bNani\b", re.I), "nah-nee"),
    (re.compile(r"\bBaka\b", re.I), "bah-kah"),
    (re.compile(r"\bSugoi\b", re.I), "soo-goy"),
    (re.compile(r"\bKawaii\b", re.I), "kah-wah-ee"),
    (re.compile(r"\bOnii-?chan\b", re.I), "oh-nee-chahn"),
    (re.compile(r"\bOnee-?chan\b", re.I), "oh-nay-chahn"),
    (re.compile(r"\bNoelle\b", re.I), "No-el"),
    (re.compile(r"\bYami\b", re.I), "Yah-mee"),
    (re.compile(r"\bYuki\b", re.I), "Yoo-kee"),
    (re.compile(r"\bTabata\b", re.I), "Tah-bah-tah"),
    (re.compile(r"\banti-magic\b", re.I), "anty-magic"),
]


def prepare_spoken_text(text: str) -> str:
    """Normalize punctuation and apply anime/manga pronunciation hints for crisp TTS."""
    s = (text or "").strip()
    if not s:
        return s
    # Replace comic double-hyphens / em-dashes with natural breath pauses
    s = re.sub(r"\s*(--+|—)\s*", ", ", s)
    # Normalize stretched ellipses and stacked punctuation
    s = re.sub(r"\.{3,}", "... ", s)
    s = re.sub(r"!{2,}", "!", s)
    s = re.sub(r"\?{2,}", "?", s)
    s = re.sub(r"\s+", " ", s).strip()
    for pat, rep in _ANIME_PRONUNCIATION:
        s = pat.sub(rep, s)
    return s


# Anime-dub Kokoro voice blends: voice_id -> list of (kokoro_voice_name, weight)
KOKORO_VOICE_MAP: dict[str, list[tuple[str, float]]] = {
    # ---- Expressive Anime Male Dub Voices
    "Puck": [("am_puck", 0.85), ("am_fenrir", 0.15)],         # Shonen protagonist: energetic, punchy
    "Fenrir": [("am_fenrir", 0.90), ("am_puck", 0.10)],       # Fierce rival / warrior
    "Algieba": [("am_michael", 0.82), ("bm_fable", 0.18)],    # Cool composed rival / strategist
    "Iapetus": [("am_liam", 0.82), ("am_puck", 0.18)],        # Earnest teen hero
    "Charon": [("am_adam", 0.78), ("bm_george", 0.22)],       # Dramatic anime narrator
    "Orus": [("am_onyx", 0.78), ("am_michael", 0.22)],        # Deep commanding captain
    "Alnilam": [("am_onyx", 0.85), ("am_fenrir", 0.15)],      # Authoritative warrior
    "Algenib": [("bm_george", 0.65), ("am_onyx", 0.35)],      # Gruff veteran / villain
    "Sadaltager": [("bm_george", 0.85), ("am_adam", 0.15)],   # Wise elder / mentor
    "Enceladus": [("am_echo", 0.85), ("am_liam", 0.15)],      # Mysterious soft male
    "Umbriel": [("am_eric", 0.85), ("am_michael", 0.15)],     # Laid-back guy
    "Rasalgethi": [("bm_fable", 0.85), ("am_michael", 0.15)], # Intellectual / scholarly
    "Schedar": [("am_echo", 0.75), ("am_onyx", 0.25)],        # Stoic / cold
    "Achird": [("am_liam", 0.75), ("am_michael", 0.25)],      # Warm friendly guy
    "Zubenelgenubi": [("am_eric", 0.70), ("am_puck", 0.30)],  # Casual delinquent
    "Sadachbia": [("am_puck", 0.90), ("am_liam", 0.10)],      # Lively young boy
    # ---- Expressive Anime Female Dub Voices
    "Autonoe": [("af_heart", 0.78), ("af_bella", 0.22)],      # Bright anime heroine (#1 expressive)
    "Zephyr": [("af_bella", 0.80), ("af_sky", 0.20)],         # Energetic upbeat girl
    "Leda": [("af_sky", 0.76), ("af_heart", 0.24)],           # Youthful cute anime girl
    "Kore": [("af_nova", 0.78), ("af_kore", 0.22)],           # Strong, fierce female lead
    "Pulcherrima": [("af_nova", 0.85), ("af_bella", 0.15)],   # Bold / assertive tomboy
    "Aoede": [("af_aoede", 0.80), ("af_heart", 0.20)],        # Breezy / dreamy
    "Despina": [("bf_emma", 0.75), ("af_aoede", 0.25)],       # Elegant / refined noblewoman
    "Erinome": [("bf_emma", 0.82), ("af_sarah", 0.18)],       # Clear, intelligent
    "Laomedeia": [("af_bella", 0.75), ("af_sky", 0.25)],      # Bubbly genki girl
    "Achernar": [("af_nicole", 0.65), ("af_heart", 0.35)],    # Soft, gentle, shy
    "Gacrux": [("bf_isabella", 0.75), ("af_kore", 0.25)],     # Mature / wise woman
    "Callirrhoe": [("af_sarah", 0.80), ("af_heart", 0.20)],   # Casual relaxed woman
    "Vindemiatrix": [("af_heart", 0.85), ("af_sarah", 0.15)], # Kind, caring
    "Sulafat": [("af_heart", 0.75), ("bf_alice", 0.25)],      # Warm, motherly
}

# Fallback Azure Edge Neural voices (crisp non-distorted expressive voices)
EDGE_VOICE_MAP: dict[str, str] = {
    "Puck": "en-US-GuyNeural",
    "Fenrir": "en-US-GuyNeural",
    "Charon": "en-US-ChristopherNeural",
    "Orus": "en-US-SteffanNeural",
    "Enceladus": "en-GB-RyanNeural",
    "Iapetus": "en-US-AndrewMultilingualNeural",
    "Umbriel": "en-US-EricNeural",
    "Algieba": "en-GB-RyanNeural",
    "Algenib": "en-US-RogerNeural",
    "Rasalgethi": "en-CA-LiamNeural",
    "Alnilam": "en-AU-WilliamNeural",
    "Schedar": "en-US-SteffanNeural",
    "Achird": "en-US-AndrewMultilingualNeural",
    "Zubenelgenubi": "en-US-EricNeural",
    "Sadachbia": "en-US-GuyNeural",
    "Sadaltager": "en-US-RogerNeural",
    "Zephyr": "en-US-JennyNeural",
    "Kore": "en-US-AriaNeural",
    "Leda": "en-US-AnaNeural",
    "Aoede": "en-US-JennyNeural",
    "Callirrhoe": "en-US-MichelleNeural",
    "Autonoe": "en-US-EmmaMultilingualNeural",
    "Despina": "en-GB-SoniaNeural",
    "Erinome": "en-GB-LibbyNeural",
    "Laomedeia": "en-US-AnaNeural",
    "Achernar": "en-US-MichelleNeural",
    "Gacrux": "en-GB-SoniaNeural",
    "Pulcherrima": "en-US-AriaNeural",
    "Vindemiatrix": "en-AU-NatashaNeural",
    "Sulafat": "en-CA-ClaraNeural",
}


def edge_voice_for(member: CastMember) -> str:
    if member.voice_id in EDGE_VOICE_MAP:
        return EDGE_VOICE_MAP[member.voice_id]
    if member.gender == "female":
        return "en-US-AriaNeural"
    if member.gender == "male":
        return "en-US-GuyNeural"
    return "en-US-ChristopherNeural"


def _kokoro_speed_and_blend(line: ScriptLine, member: CastMember) -> tuple[float, list[tuple[str, float]]]:
    """Compute anime-dub pacing & slight emotion timbre shift for Kokoro."""
    base = list(
        KOKORO_VOICE_MAP.get(
            member.voice_id,
            [("af_heart", 1.0)] if member.gender == "female" else [("am_puck", 1.0)],
        )
    )
    k = max(0.0, min(1.0, float(line.intensity or 0.5)))
    emo = (line.emotion or "").lower()

    speed = 1.04  # crisp anime dub cadence
    if line.type == LineType.narration:
        speed = 0.98
    elif line.type == LineType.thought:
        speed = 0.96
    elif any(w in emo for w in ("panic", "shock", "terrif", "fear", "alarm")):
        speed = 1.08 + 0.10 * k
    elif any(w in emo for w in ("furious", "angry", "rage", "defiant")):
        speed = 1.06 + 0.08 * k
        # Slightly heighten vocal intensity with fierce dub blend
        boost_voice = "af_nova" if member.gender == "female" else "am_fenrir"
        base = [(v, w * 0.85) for v, w in base] + [(boost_voice, 0.15)]
    elif any(w in emo for w in ("excit", "joy", "happy", "cheer")):
        speed = 1.06 + 0.06 * k
    elif any(w in emo for w in ("sad", "grief", "cry", "tender", "gentle")):
        speed = 0.95 - 0.06 * k
    elif any(w in emo for w in ("tense", "ominous", "menac", "serious")):
        speed = 0.96 - 0.04 * k
    elif "nervous" in emo:
        speed = 1.08 + 0.05 * k

    if member.age_group == "elder":
        speed -= 0.06
    elif member.age_group == "child":
        speed += 0.05

    return round(max(0.82, min(1.25, speed)), 2), base


def _edge_prosody(line: ScriptLine, member: CastMember) -> tuple[str, str, str]:
    """Gentle, distortion-free Azure Neural prosody (caps pitch to +-5Hz so pronunciation stays crystal clear)."""
    k = max(0.0, min(1.0, float(line.intensity or 0.5)))
    emo = (line.emotion or "").lower()

    rate, pitch, vol = 4, 0, 0
    if line.type == LineType.narration:
        rate, pitch, vol = -2, -2, 0
    elif line.type == LineType.thought:
        rate, pitch, vol = -4, -1, -8
    elif any(w in emo for w in ("panic", "shock", "terrif", "fear")):
        rate, pitch, vol = int(round(8 + 10 * k)), int(round(2 + 3 * k)), 6
    elif any(w in emo for w in ("furious", "angry", "rage", "defiant")):
        rate, pitch, vol = int(round(6 + 8 * k)), int(round(1 + 2 * k)), 10
    elif any(w in emo for w in ("excit", "joy", "happy")):
        rate, pitch, vol = int(round(5 + 8 * k)), int(round(2 + 2 * k)), 5
    elif any(w in emo for w in ("sad", "tender", "gentle")):
        rate, pitch, vol = int(round(-4 - 8 * k)), -2, -6
    elif any(w in emo for w in ("tense", "ominous", "menac")):
        rate, pitch, vol = int(round(-3 - 6 * k)), -3, 0

    rate = max(-18, min(22, rate))
    pitch = max(-5, min(5, pitch))
    vol = max(-15, min(15, vol))
    return f"{rate:+d}%", f"{pitch:+d}Hz", f"{vol:+d}%"


def _intensity_word(x: float) -> str:
    if x >= 0.85:
        return "extremely"
    if x >= 0.65:
        return "very"
    if x >= 0.4:
        return "noticeably"
    if x >= 0.2:
        return "slightly"
    return "subtly"


def build_tts_prompt(line: ScriptLine, member: CastMember, panel_mood: str = "") -> str:
    who = member.archetype or line.speaker_archetype or "an anime character"
    if line.type == LineType.narration:
        frame = f"Narrate like an expressive anime narrator setting a {panel_mood or 'dramatic'} scene"
    elif line.type == LineType.thought:
        frame = f"Voice the inner thoughts of {who} like an English anime dub actor, intimate and close to the mic"
    else:
        frame = f"Perform like a professional English anime dub voice actor playing {who}"
    parts = [frame, f"sounding {_intensity_word(line.intensity)} {line.emotion}"]
    if line.delivery:
        parts.append(f"delivery: {line.delivery}")
    return f"{', '.join(parts)}. Say only the quoted line:\n\"{prepare_spoken_text(line.text)}\""


def _rate_from_mime(mime: Optional[str]) -> int:
    m = re.search(r"rate=(\d+)", mime or "")
    return int(m.group(1)) if m else 24000


def pcm_to_wav(pcm: bytes, rate: int = 24000, channels: int = 1, sampwidth: int = 2) -> bytes:
    buf = io.BytesIO()
    with wave.open(buf, "wb") as wf:
        wf.setnchannels(channels)
        wf.setsampwidth(sampwidth)
        wf.setframerate(rate)
        wf.writeframes(pcm)
    return buf.getvalue()


def float32_to_wav(samples: np.ndarray, rate: int = 24000) -> bytes:
    """Peak-normalize float32 audio cleanly to -1.5 dBFS and encode 16-bit PCM WAV."""
    arr = np.asarray(samples, dtype=np.float32).ravel()
    peak = float(np.max(np.abs(arr))) if arr.size else 0.0
    if peak > 1e-4:
        arr = arr * (0.84 / peak)
    pcm16 = np.clip(arr * 32767.0, -32768, 32767).astype(np.int16).tobytes()
    return pcm_to_wav(pcm16, rate=rate)


class TTSService:
    def __init__(self, settings: Optional[Settings] = None):
        self.s = settings or get_settings()
        self._client = None
        self._kokoro = None
        self._kokoro_lock = threading.Lock()
        self._locks: dict[str, threading.Lock] = {}
        self._locks_guard = threading.Lock()
        self._async_locks: dict[str, asyncio.Lock] = {}

    @property
    def mode(self) -> str:
        eff = self.s.effective_tts_mode
        if eff == "gemini" and not self.s.gemini_enabled:
            return "kokoro" if self.s.kokoro_available else "edge"
        if eff == "kokoro" and not self.s.kokoro_available:
            return "edge"
        return eff

    @property
    def enabled(self) -> bool:
        return self.mode in ("gemini", "kokoro", "edge")

    def _get_kokoro(self):
        if self._kokoro is not None:
            return self._kokoro
        with self._kokoro_lock:
            if self._kokoro is not None:
                return self._kokoro
            from kokoro_onnx import Kokoro

            model = KOKORO_DIR / "kokoro-v1.0.int8.onnx"
            voices = KOKORO_DIR / "voices-v1.0.bin"
            log.info("Loading Kokoro-82M anime-dub TTS from %s...", KOKORO_DIR)
            self._kokoro = Kokoro(str(model), str(voices))
            return self._kokoro

    def _client_or_raise(self):
        if not self.s.gemini_enabled:
            raise RuntimeError("Gemini TTS disabled (GEMINI_API_KEY missing)")
        if self._client is None:
            from google import genai

            self._client = genai.Client(api_key=self.s.gemini_api_key)
        return self._client

    def _lock_for(self, key: str) -> threading.Lock:
        with self._locks_guard:
            return self._locks.setdefault(key, threading.Lock())

    def _async_lock_for(self, key: str) -> asyncio.Lock:
        return self._async_locks.setdefault(key, asyncio.Lock())

    def cache_key(self, line: ScriptLine, member: CastMember, mood: str, engine: Optional[str] = None) -> str:
        eng = engine or self.mode
        spoken = prepare_spoken_text(line.text)
        if eng == "gemini":
            blob = "|".join(["gemini", member.voice_id, build_tts_prompt(line, member, mood)])
        elif eng == "kokoro":
            speed, blend = _kokoro_speed_and_blend(line, member)
            bstr = ",".join(f"{v}:{w:.2f}" for v, w in blend)
            blob = "|".join(["kokoro_v1", bstr, str(speed), spoken])
        else:
            ev = edge_voice_for(member)
            rate, pitch, vol = _edge_prosody(line, member)
            blob = "|".join(["edge_v2", ev, rate, pitch, vol, spoken])
        return hashlib.sha1(blob.encode("utf-8")).hexdigest()[:16]

    def synthesize_kokoro(self, line: ScriptLine, member: CastMember, out_dir: Path, mood: str = "") -> Path:
        out_dir.mkdir(parents=True, exist_ok=True)
        key = self.cache_key(line, member, mood, engine="kokoro")
        path = out_dir / f"{key}.wav"
        if path.exists():
            return path
        with self._lock_for(key):
            if path.exists():
                return path
            k = self._get_kokoro()
            speed, blend = _kokoro_speed_and_blend(line, member)
            style = sum(k.get_voice_style(v) * w for v, w in blend)
            spoken = prepare_spoken_text(line.text)
            samples, sr = k.create(spoken, voice=style, speed=speed, lang="en-us")
            wav = float32_to_wav(samples, rate=sr)
            tmp = path.with_suffix(".tmp")
            tmp.write_bytes(wav)
            tmp.replace(path)
            log.info("Kokoro Anime TTS %s [%s %.2fx] -> %s", member.name, blend[0][0], speed, path.name)
            return path

    def synthesize_gemini(self, line: ScriptLine, member: CastMember, out_dir: Path, mood: str = "") -> Path:
        out_dir.mkdir(parents=True, exist_ok=True)
        key = self.cache_key(line, member, mood, engine="gemini")
        path = out_dir / f"{key}.wav"
        if path.exists():
            return path
        with self._lock_for(key):
            if path.exists():
                return path
            from google.genai import types

            client = self._client_or_raise()
            prompt = build_tts_prompt(line, member, mood)
            resp = client.models.generate_content(
                model=self.s.gemini_tts_model,
                contents=prompt,
                config=types.GenerateContentConfig(
                    response_modalities=["AUDIO"],
                    speech_config=types.SpeechConfig(
                        voice_config=types.VoiceConfig(
                            prebuilt_voice_config=types.PrebuiltVoiceConfig(voice_name=member.voice_id)
                        )
                    ),
                ),
            )
            part = None
            for cand in resp.candidates or []:
                for p in (cand.content.parts if cand.content else []) or []:
                    if getattr(p, "inline_data", None) and p.inline_data.data:
                        part = p
                        break
                if part:
                    break
            if part is None:
                raise RuntimeError("Gemini TTS returned no audio")
            data: bytes = part.inline_data.data
            mime = part.inline_data.mime_type or ""
            wav = data if data[:4] == b"RIFF" else pcm_to_wav(data, _rate_from_mime(mime))
            tmp = path.with_suffix(".tmp")
            tmp.write_bytes(wav)
            tmp.replace(path)
            log.info("Gemini TTS %s [%s] -> %s", member.name, member.voice_id, path.name)
            return path

    async def synthesize_edge(self, line: ScriptLine, member: CastMember, out_dir: Path, mood: str = "") -> Path:
        out_dir.mkdir(parents=True, exist_ok=True)
        key = self.cache_key(line, member, mood, engine="edge")
        path = out_dir / f"{key}.mp3"
        if path.exists():
            return path
        async with self._async_lock_for(key):
            if path.exists():
                return path
            import edge_tts

            ev = edge_voice_for(member)
            rate, pitch, vol = _edge_prosody(line, member)
            spoken = prepare_spoken_text(line.text)
            comm = edge_tts.Communicate(spoken, voice=ev, rate=rate, pitch=pitch, volume=vol)
            buf = bytearray()
            async for chunk in comm.stream():
                if chunk["type"] == "audio":
                    buf.extend(chunk["data"])
            if not buf:
                raise RuntimeError("Edge Neural TTS returned empty audio")
            tmp = path.with_suffix(".tmp")
            tmp.write_bytes(bytes(buf))
            tmp.replace(path)
            log.info("Edge Neural TTS %s [%s %s %s] -> %s", member.name, ev, rate, pitch, path.name)
            return path

    async def synthesize_async(
        self, line: ScriptLine, member: CastMember, out_dir: Path, mood: str = "", engine_override: Optional[str] = None
    ) -> tuple[Path, str]:
        eng = engine_override or self.mode
        if eng == "gemini" and self.s.gemini_enabled:
            from starlette.concurrency import run_in_threadpool

            p = await run_in_threadpool(self.synthesize_gemini, line, member, out_dir, mood)
            return p, "audio/wav"
        if eng == "kokoro" and self.s.kokoro_available:
            from starlette.concurrency import run_in_threadpool

            p = await run_in_threadpool(self.synthesize_kokoro, line, member, out_dir, mood)
            return p, "audio/wav"
        if eng == "edge":
            p = await self.synthesize_edge(line, member, out_dir, mood)
            return p, "audio/mpeg"
        raise RuntimeError("Server TTS disabled (TTS_MODE=browser)")

    async def preview_voice_async(self, voice_id: str, out_dir: Path) -> tuple[Path, str]:
        from services.voice_casting import GEMINI_VOICES

        gender = GEMINI_VOICES.get(voice_id, ("neutral", []))[0]
        dummy_member = CastMember(
            name=voice_id,
            archetype=f"{gender} anime character",
            gender=gender,  # type: ignore[arg-type]
            voice_id=voice_id,
        )
        dummy_line = ScriptLine(
            speaker=voice_id,
            speaker_archetype=dummy_member.archetype,
            type=LineType.dialogue,
            text="Wait! Don't give up yet—we're pushing past our limits right here!",
            emotion="excited",
            intensity=0.75,
            delivery="energetic anime dub delivery",
        )
        return await self.synthesize_async(dummy_line, dummy_member, out_dir, "energetic")
