"""Local visual gender, age & expression classifier for manga panels (WD-ViT-Tagger-v3 ONNX).

Trained on millions of monochrome manga and anime illustrations, this runs locally via
onnxruntime (~100ms/panel on CPU) to match male vs. female voices to the character
actually drawn in each panel when Gemini VLM is not configured.
"""
from __future__ import annotations

import csv
import logging
import threading
from dataclasses import dataclass
from pathlib import Path
from typing import Literal, Optional

import cv2
import numpy as np

log = logging.getLogger(__name__)

MODEL_DIR = Path(__file__).resolve().parent.parent / "models" / "wd_vit_v3"

_lock = threading.Lock()
_session = None
_input_name: str = ""
_input_size: int = 448
_nchw: bool = False
_tag_index: dict[str, int] = {}

MALE_TAGS = ("1boy", "2boys", "3boys", "multiple_boys", "male_focus", "solo_male")
FEMALE_TAGS = ("1girl", "2girls", "3girls", "multiple_girls", "female_focus")
MALE_HINT_TAGS = ("facial_hair", "mustache", "beard", "stubble", "muscular_male", "adam's_apple")
FEMALE_HINT_TAGS = ("breasts", "cleavage", "lipstick", "skirt", "dress", "ribbon")
MULTI_TAGS = ("2boys", "2girls", "3boys", "3girls", "multiple_boys", "multiple_girls", "crowd")
ELDER_TAGS = ("old", "old_man", "old_woman", "wrinkles", "grey_hair")
ADULT_TAGS = ("mature_male", "mature_female", "facial_hair", "mustache", "beard")
CHILD_TAGS = ("child", "loli", "shota", "toddler")

EMOTION_TAGS: list[tuple[str, str]] = [
    ("screaming", "furious"),
    ("shouting", "furious"),
    ("angry", "furious"),
    ("crying", "sad"),
    ("tears", "sad"),
    ("blushing", "tender"),
    ("smug", "smug"),
    ("evil_smile", "menacing"),
    ("grin", "excited"),
    ("smile", "happy"),
    ("surprised", "shocked"),
    ("sweatdrop", "nervous"),
    ("serious", "serious"),
]


@dataclass
class PanelVisualTraits:
    gender: Literal["male", "female", "neutral"] = "neutral"
    age_group: Literal["child", "teen", "adult", "elder"] = "teen"
    male_score: float = 0.0
    female_score: float = 0.0
    solo_score: float = 0.0
    multi_score: float = 0.0
    visual_emotion: Optional[str] = None
    scene_ambience: str = "quiet_indoor"
    scene_sfx_label: Optional[str] = None
    scene_sfx_cue: Optional[str] = None
    available: bool = False

    @property
    def single_character(self) -> bool:
        """True when the panel clearly depicts a single speaker."""
        if self.multi_score >= 0.48 and self.multi_score > self.solo_score:
            return False
        if self.male_score >= 0.45 and self.female_score >= 0.45 and abs(self.male_score - self.female_score) < 0.2:
            return False
        return True

    def archetype(self) -> str:
        if self.gender == "female":
            base = {"child": "young girl", "teen": "teenage girl", "adult": "adult woman", "elder": "elderly woman"}[
                self.age_group
            ]
            return f"{base}, expressive and determined"
        if self.gender == "male":
            base = {"child": "young boy", "teen": "teenage boy", "adult": "adult man", "elder": "elderly man"}[
                self.age_group
            ]
            return f"{base}, energetic and intense"
        return "dramatic anime speaker"


def _load() -> bool:
    global _session, _input_name, _input_size, _nchw, _tag_index
    if _session is not None:
        return bool(_session)
    with _lock:
        if _session is not None:
            return bool(_session)
        int8_path = MODEL_DIR / "model.int8.onnx"
        onnx_path = int8_path if int8_path.exists() else (MODEL_DIR / "model.onnx")
        csv_path = MODEL_DIR / "selected_tags.csv"
        if not onnx_path.exists() or not csv_path.exists():
            log.info("WD-ViT manga visual classifier not installed at %s; gender hints disabled.", MODEL_DIR)
            _session = False
            return False
        try:
            import os
            import onnxruntime as ort

            with csv_path.open("r", encoding="utf-8") as f:
                reader = csv.DictReader(f)
                _tag_index = {row["name"].strip(): idx for idx, row in enumerate(reader)}
            so = ort.SessionOptions()
            so.intra_op_num_threads = min(8, max(4, (os.cpu_count() or 6) // 2 + 2))
            so.graph_optimization_level = ort.GraphOptimizationLevel.ORT_ENABLE_ALL
            _session = ort.InferenceSession(str(onnx_path), sess_options=so, providers=["CPUExecutionProvider"])
            inp = _session.get_inputs()[0]
            _input_name = inp.name
            shape = inp.shape  # e.g. [batch, 448, 448, 3] or [batch, 3, 448, 448]
            if len(shape) == 4 and shape[1] == 3:
                _nchw = True
                _input_size = int(shape[2]) if isinstance(shape[2], int) else 448
            else:
                _nchw = False
                _input_size = int(shape[1]) if isinstance(shape[1], int) else 448
            log.info("Loaded WD-ViT-Tagger-v3 (%dx%d, %d tags)", _input_size, _input_size, len(_tag_index))
            return True
        except Exception as e:  # pragma: no cover
            log.warning("Failed to load WD-ViT manga classifier: %s", e)
            _session = False
            return False


def _preprocess(panel_bgr: np.ndarray, size: int) -> np.ndarray:
    """Pad to white square and resize to model input (WD taggers expect float32 BGR in 0..255)."""
    if panel_bgr.ndim == 2:
        panel_bgr = cv2.cvtColor(panel_bgr, cv2.COLOR_GRAY2BGR)
    h, w = panel_bgr.shape[:2]
    side = max(h, w)
    canvas = np.full((side, side, 3), 255, dtype=np.uint8)
    dy, dx = (side - h) // 2, (side - w) // 2
    canvas[dy : dy + h, dx : dx + w] = panel_bgr
    interp = cv2.INTER_AREA if side > size else cv2.INTER_CUBIC
    resized = cv2.resize(canvas, (size, size), interpolation=interp).astype(np.float32)
    if _nchw:
        return resized.transpose(2, 0, 1)[None]
    return resized[None]


def analyze_panel_visuals(panel_bgr: np.ndarray) -> PanelVisualTraits:
    """Classify the character gender, age group, and facial emotion in a manga panel crop."""
    if panel_bgr is None or panel_bgr.size == 0 or not _load():
        return PanelVisualTraits()

    blob = _preprocess(panel_bgr, _input_size)
    probs = np.asarray(_session.run(None, {_input_name: blob})[0]).ravel()  # type: ignore[union-attr]

    def p(tag: str) -> float:
        idx = _tag_index.get(tag)
        return float(probs[idx]) if idx is not None and idx < probs.size else 0.0

    male_core = max((p(t) for t in MALE_TAGS), default=0.0)
    female_core = max((p(t) for t in FEMALE_TAGS), default=0.0)
    male_hint = max((p(t) for t in MALE_HINT_TAGS), default=0.0)
    female_hint = max((p(t) for t in FEMALE_HINT_TAGS), default=0.0)
    male_score = min(1.0, male_core + 0.25 * male_hint)
    female_score = min(1.0, female_core + 0.25 * female_hint)

    solo_score = p("solo")
    multi_score = max((p(t) for t in MULTI_TAGS), default=0.0)

    gender: Literal["male", "female", "neutral"] = "neutral"
    if max(male_score, female_score) >= 0.22:
        # Danbooru taggers slightly over-predict 1girl on generic anime drawings,
        # so give male_focus / 1boy a tiny tie-break margin when scores are close.
        if male_score >= female_score * 0.85:
            gender = "male"
        else:
            gender = "female"

    age_group: Literal["child", "teen", "adult", "elder"] = "teen"
    if max((p(t) for t in ELDER_TAGS), default=0.0) >= 0.45:
        age_group = "elder"
    elif max((p(t) for t in CHILD_TAGS), default=0.0) >= 0.50:
        age_group = "child"
    elif max((p(t) for t in ADULT_TAGS), default=0.0) >= 0.40:
        age_group = "adult"

    visual_emotion: Optional[str] = None
    best_emo_p = 0.42
    for tag, emo in EMOTION_TAGS:
        val = p(tag)
        if val > best_emo_p:
            best_emo_p = val
            visual_emotion = emo

    # Infer subtle scene environment (ambience) and situational SFX directly from panel visuals
    crowd_p = max(p("crowd"), p("audience"), min(p("6+boys"), p("multiple_girls")))
    rain_p = max(p("rain"), p("raining"), p("umbrella"))
    explosion_p = max(p("explosion"), p("destruction"), p("debris"))
    sword_p = max(p("sword"), p("holding_sword"), p("katana"))
    battle_p = max(p("battle"), p("duel"), p("fighting"), p("weapon"), p("emphasis_lines"), explosion_p)
    magic_p = max(p("lightning"), p("electricity"), p("magic"), p("energy"), p("beam"), p("aura"))
    fire_p = max(p("fire"), p("flames"), p("burning"))
    outdoor_p = max(p("outdoors"), p("sky"), p("cloud"), p("mountain"), p("tree"), p("rock"), p("wind"))
    dark_p = max(p("dark"), p("night"), p("shadow"), p("horror"), p("monster"))
    emotional_p = max(p("blood_on_face"), p("crying"), p("tears"), p("spoken_ellipsis"))

    if crowd_p >= 0.42:
        scene_ambience = "crowd_arena"
    elif rain_p >= 0.35:
        scene_ambience = "rain_night"
    elif emotional_p >= 0.55 and explosion_p < 0.30 and p("battle") < 0.40:
        scene_ambience = "emotional_calm"
    elif battle_p >= 0.38 or magic_p >= 0.35 or fire_p >= 0.40:
        scene_ambience = "battle_tension"
    elif dark_p >= 0.42:
        scene_ambience = "ominous_dark"
    elif outdoor_p >= 0.36:
        scene_ambience = "wind_outdoor"
    else:
        scene_ambience = "quiet_indoor"

    scene_sfx_label: Optional[str] = None
    scene_sfx_cue: Optional[str] = None
    if explosion_p >= 0.38:
        scene_sfx_label, scene_sfx_cue = "Explosion", "explosion"
    elif crowd_p >= 0.44:
        scene_sfx_label, scene_sfx_cue = "Crowd roar", "crowd_cheer"
    elif sword_p >= 0.55 and (battle_p >= 0.32 or p("blood") >= 0.40):
        scene_sfx_label, scene_sfx_cue = "Blade clash", "sword_clash"
    elif magic_p >= 0.38:
        scene_sfx_label, scene_sfx_cue = "Energy surge", "magic_energy"
    elif fire_p >= 0.42:
        scene_sfx_label, scene_sfx_cue = "Fire rush", "wind_whoosh"
    elif p("sound_effects") >= 0.45 or p("emphasis_lines") >= 0.40:
        scene_sfx_label, scene_sfx_cue = "Dramatic impact", "menacing_rumble"

    return PanelVisualTraits(
        gender=gender,
        age_group=age_group,
        male_score=round(male_score, 3),
        female_score=round(female_score, 3),
        solo_score=round(solo_score, 3),
        multi_score=round(multi_score, 3),
        visual_emotion=visual_emotion,
        scene_ambience=scene_ambience,
        scene_sfx_label=scene_sfx_label,
        scene_sfx_cue=scene_sfx_cue,
        available=True,
    )
