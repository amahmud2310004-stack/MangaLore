"""Character-consistent voice casting.

Every speaker gets one Gemini prebuilt voice (server TTS) plus prosody hints
(Web Speech fallback). Assignments live in a per-series cast so the same
character keeps the same voice across panels *and* pages.
"""
from __future__ import annotations

import hashlib
import re
from typing import Optional

from models import BrowserVoice, Cast, CastMember, LineType

# name -> (gender, descriptive tags used for archetype matching)
GEMINI_VOICES: dict[str, tuple[str, list[str]]] = {
    # ---- male-leaning
    "Puck": ("male", ["upbeat", "cheerful", "energetic", "playful", "teen", "boy", "young"]),
    "Fenrir": ("male", ["excitable", "energetic", "hot-headed", "loud", "brash", "angry", "rival"]),
    "Charon": ("male", ["informative", "calm", "narrator", "deep", "measured"]),
    "Orus": ("male", ["firm", "serious", "stern", "commanding", "captain", "father"]),
    "Enceladus": ("male", ["breathy", "soft", "shy", "timid", "mysterious", "quiet"]),
    "Iapetus": ("male", ["clear", "earnest", "honest", "student"]),
    "Umbriel": ("male", ["easy-going", "laid-back", "relaxed", "lazy"]),
    "Algieba": ("male", ["smooth", "suave", "cool", "confident", "charming", "handsome"]),
    "Algenib": ("male", ["gravelly", "rough", "gruff", "villain", "tough", "old", "menacing", "brute"]),
    "Rasalgethi": ("male", ["informative", "intellectual", "scholarly", "scientist", "nerdy"]),
    "Alnilam": ("male", ["firm", "strong", "authoritative", "warrior", "soldier", "deep"]),
    "Schedar": ("male", ["even", "calm", "stoic", "cold", "aloof"]),
    "Achird": ("male", ["friendly", "kind", "warm", "gentle"]),
    "Zubenelgenubi": ("male", ["casual", "laid-back", "delinquent", "slacker"]),
    "Sadachbia": ("male", ["lively", "energetic", "cheerful", "kid", "child", "young"]),
    "Sadaltager": ("male", ["knowledgeable", "wise", "mentor", "old", "elderly", "grandfather", "master"]),
    # ---- female-leaning
    "Zephyr": ("female", ["bright", "cheerful", "energetic", "optimistic"]),
    "Kore": ("female", ["firm", "confident", "serious", "determined", "strong", "leader"]),
    "Leda": ("female", ["youthful", "young", "girl", "cute", "child", "kid", "little"]),
    "Aoede": ("female", ["breezy", "carefree", "airy", "dreamy"]),
    "Callirrhoe": ("female", ["easy-going", "relaxed", "casual"]),
    "Autonoe": ("female", ["bright", "optimistic", "teen", "student"]),
    "Despina": ("female", ["smooth", "elegant", "cool", "seductive", "refined", "noble"]),
    "Erinome": ("female", ["clear", "intelligent", "precise", "calm"]),
    "Laomedeia": ("female", ["upbeat", "energetic", "playful", "bubbly", "genki"]),
    "Achernar": ("female", ["soft", "gentle", "shy", "timid", "quiet", "fragile"]),
    "Gacrux": ("female", ["mature", "older", "mother", "wise", "elder", "elderly", "grandmother"]),
    "Pulcherrima": ("female", ["forward", "bold", "brash", "assertive", "tomboy", "fierce"]),
    "Vindemiatrix": ("female", ["gentle", "kind", "calm", "caring"]),
    "Sulafat": ("female", ["warm", "caring", "kind", "motherly"]),
}

RESERVED = {"narrator": "Charon", "sfx": "Fenrir"}

_MALE = r"\b(boy|man|male|guy|he|him|father|dad|brother|son|grandpa|grandfather|king|prince|uncle|mr|sir|lord|old man|monk|husband|gentleman)\b"
_FEMALE = r"\b(girl|woman|female|lady|she|her|mother|mom|sister|daughter|grandma|grandmother|queen|princess|aunt|mrs|ms|miss|wife|maid)\b"
_CHILD = r"\b(child|kid|little|toddler|young child|boy child|girl child|elementary)\b"
_TEEN = r"\b(teen|teenage|teenager|high school|student|youth|adolescent|young)\b"
_ELDER = r"\b(old|elderly|elder|aged|grandpa|grandma|grandfather|grandmother|ancient|senior)\b"


def _stable_hash(s: str) -> int:
    return int(hashlib.sha1(s.lower().encode()).hexdigest()[:8], 16)


def infer_profile(name: str, archetype: str) -> tuple[str, str]:
    text = f"{name} {archetype}".lower()
    gender = "neutral"
    if re.search(_FEMALE, text):
        gender = "female"
    elif re.search(_MALE, text):
        gender = "male"
    if re.search(_CHILD, text):
        age = "child"
    elif re.search(_ELDER, text):
        age = "elder"
    elif re.search(_TEEN, text):
        age = "teen"
    else:
        age = "adult"
    return gender, age


def browser_prosody(name: str, gender: str, age: str) -> BrowserVoice:
    base_pitch = {
        ("female", "child"): 1.45, ("female", "teen"): 1.18, ("female", "adult"): 1.08, ("female", "elder"): 0.95,
        ("male", "child"): 1.32, ("male", "teen"): 0.96, ("male", "adult"): 0.85, ("male", "elder"): 0.74,
        ("neutral", "child"): 1.35, ("neutral", "teen"): 1.05, ("neutral", "adult"): 0.95, ("neutral", "elder"): 0.85,
    }[(gender, age)]
    base_rate = {"child": 1.1, "teen": 1.05, "adult": 1.0, "elder": 0.88}[age]
    jitter = ((_stable_hash(name) % 17) - 8) / 100.0  # +-0.08 so same-profile characters differ
    return BrowserVoice(gender=gender, pitch=round(min(2.0, max(0.1, base_pitch + jitter)), 2),
                        rate=round(base_rate, 2))


def _pick_voice(name: str, archetype: str, gender: str, age: str, used: set[str]) -> str:
    key = name.strip().lower()
    if key in RESERVED and RESERVED[key] not in used:
        return RESERVED[key]
    words = set(re.findall(r"[a-z\-]+", f"{archetype} {age}".lower()))
    best, best_score = None, -1e9
    for voice, (vg, tags) in GEMINI_VOICES.items():
        if voice in RESERVED.values() and key not in RESERVED:
            penalty_reserved = 2.0  # keep narrator / sfx voices distinct when possible
        else:
            penalty_reserved = 0.0
        score = 0.0
        if gender != "neutral":
            score += 3.0 if vg == gender else -6.0
        score += 1.5 * len(words.intersection(tags))
        if voice in used:
            score -= 5.0
        score -= penalty_reserved
        score += (_stable_hash(name + voice) % 100) / 1000.0  # deterministic tie-break
        if score > best_score:
            best, best_score = voice, score
    return best or "Kore"


def normalize_speaker(name: str, line_type: LineType) -> str:
    name = (name or "").strip()
    if line_type == LineType.narration and (not name or name.lower() in {"narration", "caption", "narrator"}):
        return "Narrator"
    if line_type == LineType.sfx:
        return "SFX"
    return name or "Unknown"


def find_member(cast: Cast, name: str) -> Optional[CastMember]:
    if name in cast.members:
        return cast.members[name]
    low = name.lower()
    for k, m in cast.members.items():
        if k.lower() == low:
            return m
    return None


def ensure_member(cast: Cast, name: str, archetype: str, panel_index: int) -> tuple[CastMember, bool]:
    """Return the cast member for ``name``, creating + casting a voice if new."""
    existing = find_member(cast, name)
    if existing:
        if not existing.archetype and archetype:
            existing.archetype = archetype
        return existing, False
    gender, age = infer_profile(name, archetype)
    if name.lower() in RESERVED:
        gender, age = ("male", "adult")
    used = {m.voice_id for m in cast.members.values()}
    member = CastMember(
        name=name,
        archetype=archetype,
        gender=gender,  # type: ignore[arg-type]
        age_group=age,  # type: ignore[arg-type]
        voice_id=_pick_voice(name, archetype, gender, age, used),
        browser_voice=browser_prosody(name, gender, age),
        first_seen_panel=panel_index,
    )
    cast.members[name] = member
    return member, True


def voices_catalog() -> list[dict]:
    return [{"id": v, "gender": g, "tags": t} for v, (g, t) in GEMINI_VOICES.items()]
