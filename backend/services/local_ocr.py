"""High-accuracy local manga OCR + bubble clustering + Japanese/written SFX & scene ambience.

Architecture:
1. Whole-page 2x PP-OCRv5 detection + dedicated English recognition (``en_PP-OCRv5_rec_mobile``)
   with 180-deg angle classifier disabled so right-side-up manga text is never inverted.
2. Automatic second-opinion pass (``ch_PP-OCRv5_rec_server``) on uncertain / textured-background
   strips AND Japanese Katakana/Hiragana SFX recognition.
3. Strict written-SFX vs. spoken-dialogue differentiation using:
   - Japanese Katakana/Hiragana detection + comprehensive Japanese manga SFX lexicon,
   - OCR bounding-quad tilt angle (speech bubbles are upright <12 deg; drawn SFX is tilted),
   - speech-bubble whiteness & English SFX vocabulary.
4. Visual gender, single-speaker consistency, scene ambience, and situational SFX via
   ``panel_vision.analyze_panel_visuals`` (WD-ViT-Tagger-v3 ONNX).
"""
from __future__ import annotations

import logging
import math
import re
import threading
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
from typing import Iterator, Optional, Sequence

import cv2
import numpy as np
import wordninja

from models import LineType, Panel, PanelScript, ScriptLine, SfxEvent
from services.panel_detector import DetectedBox, xy_cut_order
from services.panel_vision import PanelVisualTraits, analyze_panel_visuals

log = logging.getLogger(__name__)

_ocr_lock = threading.Lock()
_primary_ocr = None
_server_rec_ocr = None

_WORD_COST: dict[str, float] = getattr(wordninja.DEFAULT_LANGUAGE_MODEL, "_wordcost", {})

_VALID_2 = {
    "am", "an", "as", "at", "be", "by", "do", "go", "he", "hi", "if", "in",
    "is", "it", "me", "my", "no", "of", "oh", "ok", "on", "or", "so", "to",
    "up", "us", "we", "ah", "ha", "hm", "uh", "um", "yo", "ki",
}

# Author / publisher / translator credits — never spoken aloud
_CREDIT_RE = re.compile(
    r"(translation\s*:|lettering\s*:|typesetting\s*:|viz\s*media|shonen\s*jump|"
    r"^\s*by\s+[A-Za-z\u00C0-\u024F]+\s+[A-Za-z\u00C0-\u024F]+\s*$|"
    r"story\s*(&|and)\s*art\s+by)",
    re.I,
)

# Japanese Katakana / Hiragana manga SFX -> situation-wise sound cue
_JA_CHAR_RE = re.compile(r"[\u3040-\u30FF]")
_JA_SFX_MAP: list[tuple[re.Pattern, str]] = [
    (re.compile(r"ドゴ|ドズ|ドン|ドォ|ボゴ|バァン|バーン|ドッカ|ボーン|ズド"), "explosion"),
    (re.compile(r"ガッ|ガン|バキ|ドカ|ゴッ|ボカ|ダン|バン|メキ|グシャ|ベキ"), "heavy_impact"),
    (re.compile(r"ギィ|キィ|シャキ|ズバ|ザン|ガキ|キン|ギン|シュパ|カキン|ジャキ"), "sword_clash"),
    (re.compile(r"ビリ|バチ|ピカ|ジジ|バチッ|ゴロゴロ|パチ"), "magic_energy"),
    (re.compile(r"シュッ|ビュ|ヒュ|ゴォ|ブォ|サッ|フッ|ザァ|ブワ"), "wind_whoosh"),
    (re.compile(r"ワァ|オオ|キャー|ザワ|ワー|ウォォ"), "crowd_cheer"),
    (re.compile(r"ゴゴ|ズン|ズズ|ドド|ググ"), "menacing_rumble"),
    (re.compile(r"ドキ|ドクン|トクン|ドキン"), "heartbeat"),
    (re.compile(r"ザッ|ダッ|タタタ|コツコツ|ドタ|スタ"), "heavy_footsteps"),
    (re.compile(r"ギー|キィー|ガチャ|ギギ"), "door_creak"),
    (re.compile(r"パリン|ガシャン|バリン|ピキ|パリ"), "shatter"),
    (re.compile(r"ザー|シトシト|ポツポツ|パラパラ"), "rain"),
    (re.compile(r"チーン|リン|カーン|キンコン"), "bell"),
    (re.compile(r"ハッ|ヒッ|ハァ|ゼェ"), "gasp"),
]

# Written English / romanized manga SFX — rendered as real sound effects, NEVER spoken by TTS
_SFX_WORDS = {
    "kree", "ikree", "kre", "blam", "bablamm", "ba-blam", "shree", "shreeee", "dak",
    "clonk", "thud", "whud", "boom", "kaboom", "ka-boom", "kabooooom", "ka-booooom",
    "whoosh", "swoosh", "hwoooo", "hwooo", "krak", "zzt", "scree", "bam", "pow", "wham",
    "slam", "crash", "crack", "snap", "slash", "swish", "zing", "fwoosh", "rumble",
    "creak", "creeak", "creeeak", "gii", "ba-dump", "doki", "dokun", "drip", "splash",
    "shatter", "clang", "clink", "clank", "ring", "ding", "buzz", "hiss", "roar", "growl",
    "snarl", "grr", "fsh", "vwoom", "grunch", "krikk", "zwah", "hree", "clasha", "clashm",
    "ghk", "hff", "yeep", "bang", "dah", "aah", "aaah", "aaa", "yaaa", "yaaaah", "yaaaaaah",
    "raaaah", "dogoon", "dozuun", "gogogo", "shakin", "zuba", "kiin", "biribiri", "bachi",
}

_SFX_CUE_MAP: list[tuple[re.Pattern, str]] = [
    (re.compile(r"kree|kre|shree|scree|clash|clang|slash|shakin|zuba|kiin|sword", re.I), "sword_clash"),
    (re.compile(r"kaboom|ka-?boo+m|blam|boom|dogoon|dozuun|explo", re.I), "explosion"),
    (re.compile(r"whud|thud|slam|crash|bam|wham|pow|clonk|dak|grunch|bang|doka|baki", re.I), "heavy_impact"),
    (re.compile(r"zzt|krak|vwoom|zing|buzz|biribiri|bachi|spark|zap", re.I), "magic_energy"),
    (re.compile(r"hwoo|whoosh|swoosh|fwoosh|swish|zwah|hree|fsh|wind", re.I), "wind_whoosh"),
    (re.compile(r"yaaa+h?|waaa+h?|cheer|roar", re.I), "crowd_cheer"),
    (re.compile(r"gogogo|rumble|zun|dodo", re.I), "menacing_rumble"),
    (re.compile(r"krikk|crack|shatter|snap", re.I), "shatter"),
    (re.compile(r"creak|cree+ak|gii", re.I), "door_creak"),
    (re.compile(r"step|stomp|foot", re.I), "heavy_footsteps"),
    (re.compile(r"dump|doki|dokun|heart|thump", re.I), "heartbeat"),
    (re.compile(r"ring|ding|clink|clank|bell|chime", re.I), "bell"),
    (re.compile(r"gasp|sigh|pant|ghk|hff|yeep", re.I), "gasp"),
]

# Real spoken short interjections (MUST stay dialogue, never misclassified as SFX!)
_REAL_SHORT_DIALOGUE = {
    "no", "yes", "ok", "okay", "hey", "wait", "stop", "run", "what", "why", "who",
    "how", "now", "here", "heh", "huh", "hmph", "tch", "tsk", "wow", "die", "help",
    "look", "go", "come", "move", "damn", "crap", "ouch", "ow", "ugh", "whoa", "nice",
    "good", "fine", "sure", "well", "sorry", "thanks", "please", "enough", "impossible",
    "incredible", "bastard", "idiot", "fool", "monster", "brother", "sister", "sensei",
    "captain", "master", "mother", "father", "mom", "dad", "demon", "destroyer",
}


def _get_primary_ocr():
    global _primary_ocr
    if _primary_ocr is not None:
        return _primary_ocr
    with _ocr_lock:
        if _primary_ocr is not None:
            return _primary_ocr
        from rapidocr import LangRec, ModelType, OCRVersion, RapidOCR

        log.info("Initializing RapidOCR primary (PP-OCRv5 English, multi-threaded)...")
        _primary_ocr = RapidOCR(
            params={
                "Global.use_cls": False,
                "EngineConfig.onnxruntime.intra_op_num_threads": 6,
                "Det.ocr_version": OCRVersion.PPOCRV5,
                "Det.model_type": ModelType.MOBILE,
                "Det.limit_side_len": 1900,
                "Det.box_thresh": 0.43,
                "Det.unclip_ratio": 1.72,
                "Rec.ocr_version": OCRVersion.PPOCRV5,
                "Rec.lang_type": LangRec.EN,
                "Rec.model_type": ModelType.MOBILE,
            }
        )
        return _primary_ocr


def _get_server_rec():
    """High-accuracy multilingual PP-OCRv5 server recognizer (also reads Japanese Katakana/Hiragana SFX)."""
    global _server_rec_ocr
    if _server_rec_ocr is not None:
        return _server_rec_ocr
    with _ocr_lock:
        if _server_rec_ocr is not None:
            return _server_rec_ocr
        try:
            from rapidocr import LangRec, ModelType, OCRVersion, RapidOCR

            _server_rec_ocr = RapidOCR(
                params={
                    "Global.use_det": False,
                    "Global.use_cls": False,
                    "Global.use_rec": True,
                    "EngineConfig.onnxruntime.intra_op_num_threads": 6,
                    "Rec.ocr_version": OCRVersion.PPOCRV5,
                    "Rec.lang_type": LangRec.CH,
                    "Rec.model_type": ModelType.SERVER,
                }
            )
        except Exception as e:  # pragma: no cover
            log.warning("PP-OCRv5 server recognizer unavailable (%s); using English mobile only.", e)
            _server_rec_ocr = False
        return _server_rec_ocr


@dataclass
class OcrWordBox:
    x1: float
    y1: float
    x2: float
    y2: float
    text: str
    score: float
    raw_upper: bool = True
    angle_deg: float = 0.0
    is_japanese_sfx: bool = False

    @property
    def w(self) -> float:
        return max(1.0, self.x2 - self.x1)

    @property
    def h(self) -> float:
        return max(1.0, self.y2 - self.y1)

    @property
    def cx(self) -> float:
        return (self.x1 + self.x2) / 2.0

    @property
    def cy(self) -> float:
        return (self.y1 + self.y2) / 2.0


def _is_mostly_upper(text: str) -> bool:
    letters = [c for c in text if c.isalpha()]
    return bool(letters) and (sum(1 for c in letters if c.isupper()) / len(letters) >= 0.78)


def _ja_sfx_cue(text: str) -> Optional[str]:
    if not _JA_CHAR_RE.search(text):
        return None
    for pat, cue in _JA_SFX_MAP:
        if pat.search(text):
            return cue
    # Generic katakana sound effect fallback
    if re.search(r"[\u30A0-\u30FF]{2,}", text):
        return "heavy_impact"
    return None


def _english_quality(text: str) -> float:
    words = re.findall(r"[A-Za-z']+", text)
    if not words:
        return 0.0
    known = 0
    for w in words:
        base = w.lower().split("'")[0]
        if base in _WORD_COST or base in _REAL_SHORT_DIALOGUE or _split_fused_token(w) != w:
            known += 1
    return known / len(words)


def _split_fused_token(token: str) -> str:
    m = re.match(r"^([^A-Za-z]*)([A-Za-z]+)([^A-Za-z]*)$", token)
    if not m:
        return token
    lead, core, trail = m.groups()
    low = core.lower()
    if len(core) < 3:
        return token

    orig_cost = _WORD_COST.get(low)
    if orig_cost is not None and orig_cost <= 11.8:
        return token

    parts = wordninja.split(low)
    if len(parts) < 2 or len(parts) > 3:
        return token
    total_cost = 0.0
    for p in parts:
        if len(p) == 1 and p not in ("a", "i"):
            return token
        if len(p) == 2 and p not in _VALID_2:
            return token
        c = _WORD_COST.get(p, 99.0)
        limit = 11.5 if orig_cost is not None else 12.6
        if c > limit:
            return token
        total_cost += c
    if orig_cost is not None and total_cost > orig_cost - 1.5:
        return token
    joined = " ".join(p.upper() if core.isupper() else p for p in parts)
    return f"{lead}{joined}{trail}"


def _clean_line_text(raw: str) -> str:
    txt = raw.strip()
    if not txt:
        return ""
    if _JA_CHAR_RE.search(txt):
        return txt
    txt = txt.replace("！", "!").replace("？", "?").replace("…", "...").replace("’", "'")
    txt = re.sub(r"\b1T(?=[?!.,\s]|$)", "IT", txt)
    txt = re.sub(r"\b1'([MD]|LL|VE)\b", r"I'\1", txt)
    txt = re.sub(r"\b0F\b", "OF", txt)
    txt = re.sub(r"\.{2,}", "...", txt)
    txt = re.sub(r"\bII([A-Z]{2,})", r"I\1", txt)
    tokens = [_split_fused_token(t) for t in txt.split()]
    return " ".join(tokens)


def _sort_bubble_boxes(grp: list[OcrWordBox]) -> list[OcrWordBox]:
    if len(grp) <= 1:
        return grp
    by_y = sorted(grp, key=lambda b: b.cy)
    rows: list[list[OcrWordBox]] = [[by_y[0]]]
    for b in by_y[1:]:
        ref = rows[-1][0]
        if abs(b.cy - ref.cy) <= 0.48 * min(b.h, ref.h):
            rows[-1].append(b)
        else:
            rows.append([b])
    out: list[OcrWordBox] = []
    for row in rows:
        row.sort(key=lambda b: b.x1)
        out.extend(row)
    return out


def _join_bubble_lines(grp: list[OcrWordBox]) -> str:
    ordered = _sort_bubble_boxes(grp)
    lines = [b.text.strip() for b in ordered if b.text.strip()]
    if not lines:
        return ""
    out = lines[0]
    for nxt in lines[1:]:
        if out.endswith("-") and not out.endswith("--"):
            left_m = re.search(r"([A-Za-z]+)-$", out)
            right_m = re.match(r"^([A-Za-z]+)", nxt)
            if left_m and right_m:
                combined = (left_m.group(1) + right_m.group(1)).lower()
                if combined in _WORD_COST:
                    out = out[:-1] + nxt
                    continue
            out = out + nxt
        else:
            out = out + " " + nxt
    out = re.sub(r"\s+([?!.,])", r"\1", out)
    return re.sub(r"\s+", " ", out).strip()


def _to_natural_case(text: str) -> str:
    if not _is_mostly_upper(text):
        return text

    keep_upper = {"ok", "tv", "hp", "mp", "ko", "vs", "ai", "dna", "usa", "uk"}
    words = text.split(" ")
    out: list[str] = []
    sent_start = True
    for w in words:
        m = re.match(r"^([^A-Za-z]*)([A-Za-z]+(?:[-'][A-Za-z]+)*)([^A-Za-z]*)$", w)
        if not m:
            out.append(w)
            if re.search(r"[.!?]$", w):
                sent_start = True
            continue
        pre, core, post = m.groups()
        low = core.lower()
        base = low.split("'")[0]
        if base == "i":
            rep = "I" + low[1:]
        elif base in keep_upper:
            rep = low.upper()
        elif "-" in core:
            parts = [
                p.capitalize() if (p.lower() not in _WORD_COST and len(p) > 2) else p.lower()
                for p in core.split("-")
            ]
            rep = "-".join(parts)
            if sent_start and rep:
                rep = rep[0].upper() + rep[1:]
        else:
            is_proper = len(base) >= 3 and base not in _WORD_COST
            if sent_start or is_proper:
                rep = low[0].upper() + low[1:]
            else:
                rep = low
        out.append(f"{pre}{rep}{post}")
        sent_start = bool(re.search(r"[.!?]$", post)) and not post.endswith("...")
    return " ".join(out)


def _white_ratio_box(gray: np.ndarray, x1: float, y1: float, x2: float, y2: float) -> float:
    h, w = gray.shape[:2]
    pad = 5
    rx1, ry1 = max(0, int(x1) - pad), max(0, int(y1) - pad)
    rx2, ry2 = min(w, int(x2) + pad), min(h, int(y2) + pad)
    roi = gray[ry1:ry2, rx1:rx2]
    return float((roi > 205).mean()) if roi.size else 0.0


def _is_raw_noise(box: OcrWordBox) -> bool:
    txt = box.text.strip()
    if not txt:
        return True
    if box.is_japanese_sfx:
        return box.score < 0.55
    if _CREDIT_RE.search(txt):
        return True
    if re.fullmatch(r"(\?!|!\?|!!+|\.\.\.|…)", txt):
        return box.score < 0.65
    if not re.search(r"[A-Za-z]", txt):
        return True
    if box.score < 0.62:
        return True
    alpha = re.sub(r"[^A-Za-z]", "", txt)
    if len(alpha) == 1 and alpha.upper() not in ("I", "A"):
        return True
    if len(alpha) == 1 and box.score < 0.90:
        return True
    return False


def _is_written_sfx(grp: list[OcrWordBox], bx: DetectedBox, joined: str, gray: np.ndarray) -> tuple[bool, Optional[str], str]:
    """Differentiate written/Japanese SFX from spoken dialogue with high precision.

    Returns ``(is_sfx, cue_id, source)``.
    """
    # 1. Japanese Katakana/Hiragana SFX
    if any(b.is_japanese_sfx for b in grp) or _JA_CHAR_RE.search(joined):
        return True, _ja_sfx_cue(joined) or "heavy_impact", "japanese"

    clean = re.sub(r"[^A-Za-z\-]", "", joined).lower()
    words = [re.sub(r"[^A-Za-z\-]", "", w).lower() for w in joined.split() if re.search(r"[A-Za-z]", w)]
    if not words:
        return False, None, "written"

    # Real spoken interjections ("Heh!", "Wait!", "No!") inside speech bubbles are dialogue, never SFX
    if len(words) == 1 and words[0] in _REAL_SHORT_DIALOGUE:
        return False, None, "written"

    # 2. Explicit SFX vocabulary or stretched onomatopoeia ("YAAAAAAH", "HWOOOO", "SHREEEE")
    if len(words) <= 2:
        if clean in _SFX_WORDS or all(w in _SFX_WORDS for w in words):
            return True, _sfx_cue_for(joined) or "heavy_impact", "written"
        if len(words) == 1 and re.search(r"(.)\1{2,}", clean):
            return True, _sfx_cue_for(joined) or "wind_whoosh", "written"

    # 3. Tilted short art-text (>12 deg) is almost always hand-lettered SFX (real bubbles are upright 0-5 deg)
    avg_angle = float(np.mean([b.angle_deg for b in grp]))
    white = _white_ratio_box(gray, bx.x1, bx.y1, bx.x2, bx.y2)
    if avg_angle >= 12.0 and len(words) <= 2:
        # Check if it's a tilted short SFX rather than a full English dialogue sentence
        cue = _sfx_cue_for(joined)
        if cue or white < 0.72 or _english_quality(joined) < 1.0:
            return True, cue or "heavy_impact", "written"

    return False, None, "written"


def _sfx_cue_for(text: str) -> Optional[str]:
    ja = _ja_sfx_cue(text)
    if ja:
        return ja
    for pat, cue in _SFX_CUE_MAP:
        if pat.search(text):
            return cue
    return None


def _is_narration_text(text: str) -> bool:
    return bool(re.match(r"^(page\s+\d+|chapter\s+\d+|to\s+be\s+continued)", text.strip(), re.I))


def _is_irrelevant_cluster(
    grp: list[OcrWordBox],
    bx: DetectedBox,
    joined: str,
    gray: np.ndarray,
    page_is_upper: bool,
    page_proper_names: set[str],
) -> bool:
    if not re.search(r"[A-Za-z]", joined):
        return True
    if _CREDIT_RE.search(joined):
        return True

    words = [re.sub(r"[^A-Za-z']", "", w).lower() for w in joined.split()]
    words = [w for w in words if w]
    if not words:
        return True

    avg_score = float(np.mean([b.score for b in grp]))
    white = _white_ratio_box(gray, bx.x1, bx.y1, bx.x2, bx.y2)

    def _is_real_word(w: str) -> bool:
        base = w.split("'")[0]
        return base in _WORD_COST or base in _REAL_SHORT_DIALOGUE or base in page_proper_names

    real_count = sum(1 for w in words if _is_real_word(w))
    real_ratio = real_count / len(words)

    if len(words) <= 4 and (real_ratio < 0.50 or (real_ratio <= 0.50 and white < 0.72)):
        is_name_shout = len(words) == 1 and white >= 0.65 and avg_score >= 0.92 and len(words[0]) >= 3
        if not is_name_shout:
            return True

    if len(words) == 1:
        w0 = words[0]
        b0 = grp[0]
        if not b0.raw_upper and page_is_upper and avg_score < 0.94 and w0 not in _REAL_SHORT_DIALOGUE:
            return True
        if len(w0) <= 3 and w0 not in _REAL_SHORT_DIALOGUE and w0 not in page_proper_names:
            return True
        if white < 0.50 and w0 not in _REAL_SHORT_DIALOGUE and w0 not in page_proper_names and avg_score < 0.95:
            return True

    return False


def _has_dark_divider(gray: np.ndarray, a: OcrWordBox, b: OcrWordBox) -> bool:
    top, bot = (a, b) if a.cy <= b.cy else (b, a)
    y0, y1 = int(round(top.y2)), int(round(bot.y1))
    if y1 - y0 < 4:
        return False
    x0 = max(0, int(round(max(top.x1, bot.x1))))
    x1 = min(gray.shape[1], int(round(min(top.x2, bot.x2))))
    if x1 - x0 < 35:
        return False
    strip = gray[y0:y1, x0:x1]
    if strip.size == 0:
        return False
    dark_rows = (strip < 75).mean(axis=1) > 0.88
    run = 0
    for is_dark in dark_rows:
        run = run + 1 if is_dark else 0
        if run >= 2:
            return True
    return False


def _has_vertical_gutter(gray: np.ndarray, a: OcrWordBox, b: OcrWordBox) -> bool:
    left, right = (a, b) if a.cx <= b.cx else (b, a)
    x0, x1 = int(round(left.x2)), int(round(right.x1))
    if x1 - x0 < 3:
        return False
    y0 = max(0, int(round(min(left.y1, right.y1))) - 10)
    y1 = min(gray.shape[0], int(round(max(left.y2, right.y2))) + 10)
    if y1 - y0 < 12:
        return False
    strip = gray[y0:y1, x0:x1]
    if strip.size == 0:
        return False
    return bool(((strip < 85).mean(axis=0) > 0.78).any())


def _cluster_bubbles(boxes: list[OcrWordBox], gray: np.ndarray) -> list[list[OcrWordBox]]:
    n = len(boxes)
    if n <= 1:
        return [boxes] if boxes else []
    parent = list(range(n))

    def find(x: int) -> int:
        while parent[x] != x:
            parent[x] = parent[parent[x]]
            x = parent[x]
        return x

    def union(a: int, b: int) -> None:
        ra, rb = find(a), find(b)
        if ra != rb:
            parent[ra] = rb

    for i in range(n):
        a = boxes[i]
        for j in range(i + 1, n):
            b = boxes[j]
            # Never merge tilted written SFX with upright dialogue bubbles, or Japanese SFX with English
            if a.is_japanese_sfx != b.is_japanese_sfx:
                continue
            if abs(a.angle_deg - b.angle_deg) > 15.0:
                continue
            if max(a.h, b.h) / max(1.0, min(a.h, b.h)) > 2.1:
                continue
            x_overlap = min(a.x2, b.x2) - max(a.x1, b.x1)
            min_w = min(a.w, b.w)
            close_x = (x_overlap >= 0.15 * min_w) or (abs(a.cx - b.cx) <= 0.45 * max(a.w, b.w))
            v_gap = max(a.y1, b.y1) - min(a.y2, b.y2)
            if close_x and -0.45 * min(a.h, b.h) <= v_gap <= 1.2 * max(a.h, b.h):
                if not _has_dark_divider(gray, a, b):
                    union(i, j)
                    continue
            y_overlap = min(a.y2, b.y2) - max(a.y1, b.y1)
            h_gap = max(a.x1, b.x1) - min(a.x2, b.x2)
            if y_overlap >= 0.55 * min(a.h, b.h) and 0 <= h_gap <= 0.55 * max(a.h, b.h):
                if not _has_vertical_gutter(gray, a, b):
                    union(i, j)

    groups: dict[int, list[OcrWordBox]] = {}
    for i, b in enumerate(boxes):
        groups.setdefault(find(i), []).append(b)
    return list(groups.values())


def _infer_emotion(
    text: str, rel_font_size: float, line_type: LineType, visual_emo: Optional[str] = None
) -> tuple[str, float, str]:
    if line_type == LineType.narration:
        return "dramatic", 0.45, "clear, measured narrator voice"

    boost = 0.12 if rel_font_size >= 1.55 else 0.0
    if "?!" in text or "!?" in text:
        return "shocked", min(1.0, round(0.84 + boost, 2)), "urgent, incredulous, raising voice"
    if "!!" in text:
        return "furious", min(1.0, round(0.88 + boost, 2)), "loud, intense, forceful"
    if text.endswith("!"):
        emo = visual_emo if visual_emo in ("furious", "happy", "shocked", "excited") else "excited"
        return emo, min(1.0, round(0.72 + boost, 2)), "energetic, emphatic"
    if text.endswith("?"):
        return "curious", min(1.0, round(0.50 + boost, 2)), "questioning, rising inflection"
    if "..." in text:
        return "tense", min(1.0, round(0.48 + boost, 2)), "slow, hushed, trailing off"
    if rel_font_size >= 1.55:
        return "dramatic", 0.78, "bold, commanding emphasis"
    if visual_emo:
        return visual_emo, 0.58, f"expressive, {visual_emo} tone"
    return "determined", 0.52, "clear, steady conversational pace"


def _maybe_refine_with_server(
    work_bgr: np.ndarray, pts, raw_txt: str, score: float
) -> tuple[str, float, bool]:
    """Second-opinion pass using multilingual PP-OCRv5 server recognizer.

    Also detects Japanese Katakana/Hiragana SFX when English mobile OCR outputs
    low-confidence gibberish on Japanese katakana lettering.
    Returns ``(text, score, is_japanese_sfx)``.
    """
    cleaned = _clean_line_text(raw_txt)
    if score >= 0.85 and _english_quality(cleaned) >= 1.0:
        return raw_txt, score, False
    srv = _get_server_rec()
    if not srv:
        return raw_txt, score, False
    H, W = work_bgr.shape[:2]
    xs = [float(p[0]) for p in pts]
    ys = [float(p[1]) for p in pts]
    pad = 4
    x1, y1 = max(0, int(min(xs)) - pad), max(0, int(min(ys)) - pad)
    x2, y2 = min(W, int(max(xs)) + pad), min(H, int(max(ys)) + pad)
    if x2 - x1 < 8 or y2 - y1 < 8:
        return raw_txt, score, False
    # Upscale only this uncertain strip 1.6x so server rec reads tiny textured letters crisply
    crop = cv2.resize(work_bgr[y1:y2, x1:x2], None, fx=1.6, fy=1.6, interpolation=cv2.INTER_CUBIC)
    res = srv(crop)
    if not res or not res.txts or not res.scores:
        return raw_txt, score, False
    alt = str(res.txts[0]).strip()
    alt_score = float(res.scores[0])

    # Recognize genuine Japanese Katakana / Hiragana manga SFX!
    if _JA_CHAR_RE.search(alt) and alt_score >= 0.70 and _ja_sfx_cue(alt):
        return alt, alt_score, True

    # Otherwise reject random non-Latin hallucinations on English dialogue
    if any(ord(c) > 0x024F and c not in "…—–’‘“”！？" for c in alt):
        return raw_txt, score, False
    alt_clean = _clean_line_text(alt)
    q_orig = _english_quality(cleaned)
    q_alt = _english_quality(alt_clean)
    if (q_alt > q_orig and alt_score >= 0.72) or (q_alt >= q_orig and alt_score > score + 0.04):
        return alt, alt_score, False
    return raw_txt, score, False


def _quad_angle_deg(pts) -> float:
    dx = float(pts[1][0]) - float(pts[0][0])
    dy = float(pts[1][1]) - float(pts[0][1])
    ang = abs(math.degrees(math.atan2(dy, dx)))
    return min(ang, abs(180.0 - ang))


def _run_raw_ocr(image_bgr: np.ndarray) -> list[OcrWordBox]:
    h, w = image_bgr.shape[:2]
    max_side = max(h, w)
    # 1.6x (capped at 1900px) hits the sweet spot: crisp edge letters ("probably", "out of")
    # while staying ~2x faster than 2.0x full-res detection.
    scale = min(1.6, 1900.0 / float(max_side)) if max_side > 1180 else 1.6
    scale = max(1.0, scale)
    work = (
        cv2.resize(image_bgr, (round(w * scale), round(h * scale)), interpolation=cv2.INTER_CUBIC)
        if scale > 1.03
        else image_bgr
    )
    res = _get_primary_ocr()(work)
    boxes: list[OcrWordBox] = []
    if res is not None and res.boxes is not None and res.txts is not None and res.scores is not None:
        for pts, txt, score in zip(res.boxes, res.txts, res.scores):
            raw = str(txt).strip()
            sc = float(score)
            is_ja = False
            if sc >= 0.35 and raw:
                raw, sc, is_ja = _maybe_refine_with_server(work, pts, raw, sc)
            xs = [float(p[0]) / scale for p in pts]
            ys = [float(p[1]) / scale for p in pts]
            wb = OcrWordBox(
                min(xs),
                min(ys),
                max(xs),
                max(ys),
                raw,
                sc,
                _is_mostly_upper(raw),
                _quad_angle_deg(pts),
                is_ja,
            )
            if _is_raw_noise(wb):
                continue
            wb.text = _clean_line_text(wb.text)
            if wb.text:
                boxes.append(wb)
    return boxes


class _SpeakerTracker:
    def __init__(self) -> None:
        self.counts = {"male": 0, "female": 0}
        self.last_speaker: Optional[str] = None
        self.last_archetype: str = ""
        self.last_gender: str = "neutral"
        self.last_ended_ellipsis: bool = False
        self.last_ambience: str = "quiet_indoor"

    def _next_for(self, gender: str, age_group: str, archetype: str) -> tuple[str, str]:
        if gender == "female":
            self.counts["female"] += 1
            slot = ((self.counts["female"] - 1) % 3) + 1
            label = f"Female Voice {slot}"
            traits = {
                1: f"{'adult woman' if age_group == 'adult' else 'teenage girl'}, bright and expressive",
                2: f"{'adult woman' if age_group == 'adult' else 'teenage girl'}, calm and determined",
                3: f"{'elderly woman' if age_group == 'elder' else 'young woman'}, bold and assertive",
            }[slot]
            return label, traits
        if gender == "male":
            self.counts["male"] += 1
            slot = ((self.counts["male"] - 1) % 3) + 1
            label = f"Male Voice {slot}"
            if age_group == "adult":
                traits = {
                    1: "adult man, firm and commanding",
                    2: "adult man, deep and serious",
                    3: "adult man, gruff and intense",
                }[slot]
            elif age_group == "elder":
                traits = "elderly man, wise and gravelly"
            else:
                traits = {
                    1: "teenage boy, energetic and intense",
                    2: "teenage boy, cool and composed",
                    3: "young man, earnest and strong",
                }[slot]
            return label, traits
        return "Narrator", archetype or "calm dramatic narrator"

    def pick_for_panel(self, traits: PanelVisualTraits, first_text: str) -> tuple[str, str]:
        starts_cont = first_text.lstrip().startswith("...")
        if self.last_speaker and self.last_speaker != "Narrator":
            if traits.gender == "neutral" and traits.available:
                if starts_cont or len(first_text.split()) <= 2:
                    return self.last_speaker, self.last_archetype
                return "Narrator", "calm dramatic narrator"
            if (self.last_ended_ellipsis or starts_cont) and traits.gender == self.last_gender:
                return self.last_speaker, self.last_archetype

        if traits.gender == "neutral":
            return "Narrator", "calm dramatic narrator"
        return self._next_for(traits.gender, traits.age_group, traits.archetype())

    def pick_distinct_in_panel(
        self, traits: PanelVisualTraits, current_speaker: str
    ) -> tuple[str, str]:
        if traits.gender == "neutral":
            return current_speaker, self.last_archetype
        spk, arch = self._next_for(traits.gender, traits.age_group, traits.archetype())
        if spk == current_speaker:
            spk, arch = self._next_for(traits.gender, traits.age_group, traits.archetype())
        return spk, arch

    def record(self, speaker: str, archetype: str, gender: str, text: str) -> None:
        self.last_speaker = speaker
        self.last_archetype = archetype
        if gender in ("male", "female"):
            self.last_gender = gender
        self.last_ended_ellipsis = text.rstrip().endswith("...")


def _bubble_subregion_crop(page_bgr: np.ndarray, panel_bbox: Sequence[int], bx: DetectedBox) -> np.ndarray:
    px1, py1, px2, py2 = panel_bbox
    pw, ph = max(1, px2 - px1), max(1, py2 - py1)
    bcx, bcy = (bx.x1 + bx.x2) / 2.0, (bx.y1 + bx.y2) / 2.0
    if ph >= pw:
        mid_y = (py1 + py2) // 2
        return page_bgr[py1:mid_y, px1:px2] if bcy < mid_y else page_bgr[mid_y:py2, px1:px2]
    mid_x = (px1 + px2) // 2
    return page_bgr[py1:py2, px1:mid_x] if bcx < mid_x else page_bgr[py1:py2, mid_x:px2]


def _bubbles_far_apart(a: DetectedBox, b: DetectedBox, panel_bbox: Sequence[int]) -> bool:
    pw = max(1.0, float(panel_bbox[2] - panel_bbox[0]))
    ph = max(1.0, float(panel_bbox[3] - panel_bbox[1]))
    dx = abs((a.x1 + a.x2) / 2.0 - (b.x1 + b.x2) / 2.0) / pw
    dy = abs((a.y1 + a.y2) / 2.0 - (b.y1 + b.y2) / 2.0) / ph
    return max(dx, dy) >= 0.38


def _build_panel_script(
    clusters: list[tuple[DetectedBox, list[OcrWordBox]]],
    page_bgr: np.ndarray,
    gray: np.ndarray,
    panel_bbox: Sequence[int],
    panel_index: int,
    direction: str,
    page_is_upper: bool,
    page_proper_names: set[str],
    median_h: float,
    tracker: _SpeakerTracker,
    page_traits: Optional[PanelVisualTraits] = None,
) -> PanelScript:
    ordered_boxes = xy_cut_order([m[0] for m in clusters], direction=direction) if clusters else []
    by_id = {id(m[0]): m[1] for m in clusters}

    spoken_bubbles: list[tuple[DetectedBox, list[OcrWordBox], str, bool]] = []
    sfx_events: list[SfxEvent] = []
    seen_cues: set[str] = set()

    for box in ordered_boxes:
        grp = by_id[id(box)]
        joined = _join_bubble_lines(grp)
        if not joined or _CREDIT_RE.search(joined):
            continue

        is_sfx, cue, src = _is_written_sfx(grp, box, joined, gray)
        if is_sfx:
            if cue and cue not in seen_cues:
                seen_cues.add(cue)
                sfx_events.append(SfxEvent(label=joined, cue=cue, source=src))  # type: ignore[arg-type]
            continue

        if _is_irrelevant_cluster(grp, box, joined, gray, page_is_upper, page_proper_names):
            continue
        spoken_bubbles.append((box, grp, joined, _is_narration_text(joined)))

    # Run per-panel INT8 WD-ViT (0.31s/panel) ONLY on panels with spoken dialogue;
    # silent panels reuse the parallel whole-page scene traits at zero extra latency!
    px1, py1, px2, py2 = [int(v) for v in panel_bbox]
    has_dialogue = any(not is_narr for _, _, _, is_narr in spoken_bubbles)

    if has_dialogue:
        panel_crop = page_bgr[max(0, py1) : max(1, py2), max(0, px1) : max(1, px2)]
        traits = analyze_panel_visuals(panel_crop)
    else:
        traits = page_traits or PanelVisualTraits()

    # Add situation-wise visual SFX when no written SFX was already captured on this panel
    if not sfx_events and traits.scene_sfx_cue and traits.scene_sfx_label:
        sfx_events.append(SfxEvent(label=traits.scene_sfx_label, cue=traits.scene_sfx_cue, source="scene"))

    # Keep background ambience smooth across floating/close-up panels
    ambience = traits.scene_ambience
    if ambience == "quiet_indoor" and tracker.last_ambience != "quiet_indoor" and traits.solo_score > 0.65:
        ambience = tracker.last_ambience
    else:
        tracker.last_ambience = ambience

    if not spoken_bubbles:
        mood = "dramatic" if sfx_events else "quiet"
        return PanelScript(
            panel_index=panel_index,
            panel_mood=mood,
            panel_ambience=ambience,
            sfx_events=sfx_events,
            lines=[],
        )

    lines: list[ScriptLine] = []
    panel_speaker: Optional[str] = None
    panel_archetype: str = ""
    panel_gender: str = traits.gender
    prev_dialogue_box: Optional[DetectedBox] = None
    first_cue = sfx_events[0].cue if sfx_events else None

    for idx, (box, grp, joined, is_narr) in enumerate(spoken_bubbles):
        natural = _to_natural_case(joined)
        avg_h = float(np.mean([b.h for b in grp]))
        rel_h = avg_h / max(1.0, median_h)

        if is_narr:
            ltype = LineType.narration
            speaker = "Narrator"
            archetype = "calm adult narrator"
            line_emo_hint = None
        else:
            if panel_speaker is None:
                if not traits.single_character and len(spoken_bubbles) > 1:
                    sub_traits = analyze_panel_visuals(_bubble_subregion_crop(page_bgr, panel_bbox, box))
                    use_traits = sub_traits if sub_traits.gender != "neutral" else traits
                else:
                    use_traits = traits
                panel_speaker, panel_archetype = tracker.pick_for_panel(use_traits, natural)
                panel_gender = use_traits.gender
                speaker, archetype = panel_speaker, panel_archetype
                line_emo_hint = use_traits.visual_emotion
            elif (
                not traits.single_character
                and prev_dialogue_box is not None
                and _bubbles_far_apart(prev_dialogue_box, box, panel_bbox)
            ):
                sub_traits = analyze_panel_visuals(_bubble_subregion_crop(page_bgr, panel_bbox, box))
                use_traits = sub_traits if sub_traits.gender != "neutral" else traits
                speaker, archetype = tracker.pick_distinct_in_panel(use_traits, panel_speaker)
                panel_speaker, panel_archetype, panel_gender = speaker, archetype, use_traits.gender
                line_emo_hint = use_traits.visual_emotion
            else:
                speaker, archetype = panel_speaker, panel_archetype
                line_emo_hint = traits.visual_emotion

            ltype = LineType.narration if speaker == "Narrator" else LineType.dialogue
            prev_dialogue_box = box
            tracker.record(speaker, archetype, panel_gender, natural)

        emotion, intensity, delivery = _infer_emotion(natural, rel_h, ltype, line_emo_hint)
        cue = first_cue if idx == 0 else None

        lines.append(
            ScriptLine(
                speaker=speaker,
                speaker_archetype=archetype,
                type=ltype,
                text=natural,
                emotion=emotion,
                intensity=intensity,
                delivery=delivery,
                sfx_cue=cue,
            )
        )

    mood = lines[0].emotion if lines else "quiet"
    return PanelScript(
        panel_index=panel_index,
        panel_mood=mood,
        panel_ambience=ambience,
        sfx_events=sfx_events,
        lines=lines,
    )


def _extract_page_proper_names(clusters: list[list[OcrWordBox]]) -> set[str]:
    names: set[str] = set()
    for grp in clusters:
        joined = _join_bubble_lines(grp)
        if _JA_CHAR_RE.search(joined):
            continue
        words = [re.sub(r"[^A-Za-z']", "", w).lower() for w in joined.split()]
        words = [w for w in words if w]
        if len(words) < 3:
            continue
        english_hits = sum(1 for w in words if w.split("'")[0] in _WORD_COST)
        if english_hits / len(words) < 0.55:
            continue
        for w in words:
            base = w.split("'")[0]
            if len(base) >= 3 and base not in _WORD_COST and base not in _SFX_WORDS:
                names.add(base)
    return names


def iter_ocr_page_to_scripts(
    page_bgr: np.ndarray,
    panels: Sequence[Panel],
    direction: str = "rtl",
) -> Iterator[PanelScript]:
    """Stream PanelScripts incrementally as fast as possible:
    1) Run RapidOCR (1.25x, 6 threads) and whole-page WD-ViT scene baseline IN PARALLEL.
    2) Yield each panel immediately once its visual gender check completes (so SSE Panel 1 arrives
       in ~1s instead of waiting for every panel on the page!).
    """
    if not panels:
        return
    gray = cv2.cvtColor(page_bgr, cv2.COLOR_BGR2GRAY)

    # Parallelize whole-page OCR + whole-page scene ambience baseline (ONNX releases the GIL)
    with ThreadPoolExecutor(max_workers=2) as pool:
        f_ocr = pool.submit(_run_raw_ocr, page_bgr)
        f_page_vis = pool.submit(analyze_panel_visuals, page_bgr)
        all_boxes = f_ocr.result()
        page_traits = f_page_vis.result()

    upper_boxes = sum(1 for b in all_boxes if b.raw_upper and len(b.text) >= 4)
    page_is_upper = upper_boxes >= max(2, int(0.5 * len(all_boxes))) if all_boxes else True
    median_h = float(np.median([b.h for b in all_boxes])) if all_boxes else 18.0

    raw_clusters = _cluster_bubbles(all_boxes, gray)
    page_proper_names = _extract_page_proper_names(raw_clusters)
    per_panel: dict[int, list[tuple[DetectedBox, list[OcrWordBox]]]] = {p.index: [] for p in panels}

    for grp in raw_clusters:
        bx = DetectedBox(
            min(b.x1 for b in grp),
            min(b.y1 for b in grp),
            max(b.x2 for b in grp),
            max(b.y2 for b in grp),
        )
        bcx, bcy = (bx.x1 + bx.x2) / 2.0, (bx.y1 + bx.y2) / 2.0

        best_idx: Optional[int] = None
        best_overlap = 0.0
        for p in panels:
            x1, y1, x2, y2 = p.bbox_px
            iw = max(0.0, min(bx.x2, x2) - max(bx.x1, x1))
            ih = max(0.0, min(bx.y2, y2) - max(bx.y1, y1))
            ov = iw * ih
            if ov > best_overlap:
                best_overlap = ov
                best_idx = p.index
        if best_idx is None:
            best_dist = 20.0
            for p in panels:
                x1, y1, x2, y2 = p.bbox_px
                dx = max(x1 - bcx, 0.0, bcx - x2)
                dy = max(y1 - bcy, 0.0, bcy - y2)
                d = (dx * dx + dy * dy) ** 0.5
                if d < best_dist:
                    best_dist = d
                    best_idx = p.index
        if best_idx is not None:
            per_panel[best_idx].append((bx, grp))

    tracker = _SpeakerTracker()
    for p in panels:
        yield _build_panel_script(
            per_panel[p.index],
            page_bgr,
            gray,
            p.bbox_px,
            p.index,
            direction,
            page_is_upper,
            page_proper_names,
            median_h,
            tracker,
            page_traits=page_traits,
        )


def ocr_page_to_scripts(
    page_bgr: np.ndarray,
    panels: Sequence[Panel],
    direction: str = "rtl",
) -> list[PanelScript]:
    return list(iter_ocr_page_to_scripts(page_bgr, panels, direction))


def ocr_panel_to_script(
    crop_bgr: np.ndarray,
    panel_index: int,
    direction: str = "rtl",
) -> PanelScript:
    gray = cv2.cvtColor(crop_bgr, cv2.COLOR_BGR2GRAY)
    boxes = _run_raw_ocr(crop_bgr)
    upper_boxes = sum(1 for b in boxes if b.raw_upper and len(b.text) >= 4)
    page_is_upper = upper_boxes >= max(2, int(0.5 * len(boxes))) if boxes else True
    median_h = float(np.median([b.h for b in boxes])) if boxes else 18.0
    raw_clusters = _cluster_bubbles(boxes, gray)
    names = _extract_page_proper_names(raw_clusters)
    clusters = [
        (DetectedBox(min(b.x1 for b in g), min(b.y1 for b in g), max(b.x2 for b in g), max(b.y2 for b in g)), g)
        for g in raw_clusters
    ]
    h, w = crop_bgr.shape[:2]
    return _build_panel_script(
        clusters, crop_bgr, gray, [0, 0, w, h], panel_index, direction, page_is_upper, names, median_h, _SpeakerTracker()
    )
