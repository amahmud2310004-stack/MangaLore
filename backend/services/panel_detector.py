"""Step A - automatic panel detection, reading-order sorting and padded cropping.

Pipeline
--------
1. A pluggable ``PanelDetector`` returns raw pixel boxes for an image.
     * ``OpenCVPanelDetector``  - zero-setup gutter/contour segmentation (default)
     * ``MagiPanelDetector``    - Magi v2 (ragavsachdeva/magiv2) via Hugging Face
     * ``YoloOnnxPanelDetector``- any YOLOv8/v11 manga-panel model exported to ONNX
   Selected with ``PANEL_DETECTOR_MODE=opencv|magi|yolo``.
2. Double-page spreads (width / height > 1.15) are processed half by half
   (right half first for RTL) unless a detected panel spans the centre gutter.
3. Boxes are put in reading order with Recursive XY-Cut (rows top->bottom,
   columns right->left for RTL / left->right for LTR, top-right-corner fallback
   for overlapping / slanted panels).
4. Every panel is cropped with padding (3% of page size, clamped to bounds) so
   speech bubbles that overflow the panel border are not clipped.
"""
from __future__ import annotations

import logging
import threading
from abc import ABC, abstractmethod
from dataclasses import dataclass, field
from pathlib import Path
from typing import Literal, Optional, Sequence

import cv2
import numpy as np

from config import Settings, get_settings
from models import Panel

log = logging.getLogger(__name__)

Side = Literal["single", "right", "left", "center"]


# =============================================================================
# Data types & interface
# =============================================================================
@dataclass
class DetectedBox:
    """Pixel-space box ``[x1, y1, x2, y2]`` (x2/y2 exclusive)."""

    x1: float
    y1: float
    x2: float
    y2: float
    confidence: float = 1.0
    side: Side = "single"

    @property
    def w(self) -> float:
        return self.x2 - self.x1

    @property
    def h(self) -> float:
        return self.y2 - self.y1

    @property
    def area(self) -> float:
        return max(0.0, self.w) * max(0.0, self.h)

    def offset(self, dx: float, dy: float) -> "DetectedBox":
        return DetectedBox(self.x1 + dx, self.y1 + dy, self.x2 + dx, self.y2 + dy, self.confidence, self.side)

    def intersection(self, o: "DetectedBox") -> float:
        iw = min(self.x2, o.x2) - max(self.x1, o.x1)
        ih = min(self.y2, o.y2) - max(self.y1, o.y1)
        return max(0.0, iw) * max(0.0, ih)


class PanelDetector(ABC):
    """Pluggable panel detector. Implementations only need ``detect_boxes``."""

    name: str = "base"

    @abstractmethod
    def detect_boxes(self, image_bgr: np.ndarray) -> list[DetectedBox]:
        """Return unordered panel boxes in pixel coordinates of ``image_bgr``."""


# =============================================================================
# 1) Default zero-setup detector: OpenCV gutter / contour segmentation
# =============================================================================
class OpenCVPanelDetector(PanelDetector):
    """Adaptive threshold + morphological closing + nested-contour filtering,
    refined by recursive gutter (white-strip) splitting and ink-tightening."""

    name = "opencv"

    def __init__(self, min_area_ratio: float = 0.015, work_max_side: int = 1600):
        self.min_area_ratio = min_area_ratio
        self.work_max_side = work_max_side

    # ---------------------------------------------------------------- public
    def detect_boxes(self, image_bgr: np.ndarray) -> list[DetectedBox]:
        H, W = image_bgr.shape[:2]
        scale = min(1.0, self.work_max_side / float(max(H, W)))
        img = image_bgr if scale >= 1.0 else cv2.resize(
            image_bgr, (round(W * scale), round(H * scale)), interpolation=cv2.INTER_AREA
        )
        gray = img if img.ndim == 2 else cv2.cvtColor(img, cv2.COLOR_BGR2GRAY)
        h, w = gray.shape
        page_area = float(h * w)
        min_area = self.min_area_ratio * page_area

        ink = self._ink_mask(gray)
        rects = self._contour_candidates(ink, min_area)

        # Gutter splitting separates panels whose contours merged (e.g. a bubble
        # bridging the gutter or narrow 3-4px vertical gutters on digital manga).
        min_gutter = max(2, int(round(min(h, w) * 0.0025)))
        split: list[tuple[int, int, int, int]] = []
        for r in rects:
            split.extend(self._split_by_gutters(ink, r, min_gutter, min_area, depth=0))

        boxes: list[DetectedBox] = []
        for (x1, y1, x2, y2) in split:
            t = self._tighten(ink, (x1, y1, x2, y2))
            if t is None:
                continue
            tx1, ty1, tx2, ty2 = t
            bw, bh = tx2 - tx1, ty2 - ty1
            if bw * bh < min_area or bw < 0.04 * w or bh < 0.04 * h:
                continue
            boxes.append(DetectedBox(tx1, ty1, tx2, ty2))

        boxes = _dedupe_contained(boxes, contain_thresh=0.85)

        if not boxes:  # splash page / nothing detectable -> whole (tightened) page
            t = self._tighten(ink, (0, 0, w, h)) or (0, 0, w, h)
            boxes = [DetectedBox(*t, confidence=0.5)]

        inv = 1.0 / scale
        return [
            DetectedBox(
                max(0.0, b.x1 * inv), max(0.0, b.y1 * inv),
                min(float(W), b.x2 * inv), min(float(H), b.y2 * inv), b.confidence,
            )
            for b in boxes
        ]

    # ---------------------------------------------------------------- helpers
    @staticmethod
    def _ink_mask(gray: np.ndarray) -> np.ndarray:
        """Binary mask (255 = ink / artwork, 0 = paper / gutter)."""
        h, w = gray.shape
        # Pages with black gutters: invert so gutters become "paper".
        border = np.concatenate([gray[:4].ravel(), gray[-4:].ravel(), gray[:, :4].ravel(), gray[:, -4:].ravel()])
        if np.median(border) < 90:
            gray = 255 - gray

        blur = cv2.GaussianBlur(gray, (3, 3), 0)
        block = max(15, (min(h, w) // 25) | 1)
        adaptive = cv2.adaptiveThreshold(
            blur, 255, cv2.ADAPTIVE_THRESH_MEAN_C, cv2.THRESH_BINARY_INV, block, 8
        )
        paper = float(np.percentile(blur, 95))
        _, dark = cv2.threshold(blur, max(60.0, min(paper - 30.0, 225.0)), 255, cv2.THRESH_BINARY_INV)
        mask = cv2.bitwise_or(adaptive, dark)
        # Remove isolated specks (scan noise, screentone dust in gutters)
        mask = cv2.morphologyEx(mask, cv2.MORPH_OPEN, np.ones((2, 2), np.uint8))
        return mask

    def _contour_candidates(self, ink: np.ndarray, min_area: float) -> list[tuple[int, int, int, int]]:
        h, w = ink.shape
        k = max(3, int(round(min(h, w) * 0.004)))
        closed = cv2.morphologyEx(ink, cv2.MORPH_CLOSE, cv2.getStructuringElement(cv2.MORPH_RECT, (k, k)))

        # If a scan has a solid black scanner frame hugging all 4 outer edges, clear it
        # so RETR_EXTERNAL finds the real panels inside instead of the scan border.
        edge = max(4, int(round(min(h, w) * 0.015)))
        if (
            closed[:edge, :].mean() > 160
            and closed[-edge:, :].mean() > 160
            and closed[:, :edge].mean() > 160
            and closed[:, -edge:].mean() > 160
        ):
            closed[:edge, :] = 0
            closed[-edge:, :] = 0
            closed[:, :edge] = 0
            closed[:, -edge:] = 0

        # Use RETR_EXTERNAL so interior white gaps inside panel artwork (hair, clothes,
        # speed lines, light shafts) are never misclassified as separate panels.
        contours, _ = cv2.findContours(closed, cv2.RETR_EXTERNAL, cv2.CHAIN_APPROX_SIMPLE)
        if not contours:
            return []
        page_area = float(h * w)

        keep: list[tuple[int, int, int, int]] = []
        for c in contours:
            x, y, cw, ch = cv2.boundingRect(c)
            if cw * ch < min_area or cw < 0.04 * w or ch < 0.04 * h:
                continue
            # Reject very sparse contours (isolated thin lines / margin text runs)
            if cv2.contourArea(c) < 0.22 * cw * ch and cw * ch < 0.5 * page_area:
                continue
            keep.append((x, y, x + cw, y + ch))
        return keep

    def _split_by_gutters(
        self, ink: np.ndarray, rect: tuple[int, int, int, int], min_gutter: int, min_area: float, depth: int
    ) -> list[tuple[int, int, int, int]]:
        x1, y1, x2, y2 = rect
        if depth > 6 or (x2 - x1) * (y2 - y1) < 2 * min_area:
            return [rect]
        roi = ink[y1:y2, x1:x2] > 0
        for axis in (1, 0):  # 1: horizontal gutters (rows) first, 0: vertical gutters (cols)
            cut = _find_gutter(roi if axis == 1 else roi.T, min_gutter)
            if cut is None:
                continue
            a0, a1 = cut
            if axis == 1:
                parts = [(x1, y1, x2, y1 + a0), (x1, y1 + a1, x2, y2)]
            else:
                parts = [(x1, y1, x1 + a0, y2), (x1 + a1, y1, x2, y2)]
            if all((p[2] - p[0]) * (p[3] - p[1]) >= 0.5 * min_area for p in parts):
                out: list[tuple[int, int, int, int]] = []
                for p in parts:
                    out.extend(self._split_by_gutters(ink, p, min_gutter, min_area, depth + 1))
                return out
        return [rect]

    @staticmethod
    def _tighten(ink: np.ndarray, rect: tuple[int, int, int, int]) -> Optional[tuple[int, int, int, int]]:
        x1, y1, x2, y2 = rect
        roi = ink[y1:y2, x1:x2] > 0
        if roi.size == 0:
            return None
        rows = np.where(roi.mean(axis=1) > 0.01)[0]
        cols = np.where(roi.mean(axis=0) > 0.01)[0]
        if rows.size == 0 or cols.size == 0:
            return None
        return (x1 + int(cols[0]), y1 + int(rows[0]), x1 + int(cols[-1]) + 1, y1 + int(rows[-1]) + 1)


def _find_gutter(roi: np.ndarray, min_len: int,
                 strict_ink: float = 0.04, relaxed_ink: float = 0.25) -> Optional[tuple[int, int]]:
    """Find the widest interior gutter (run of rows) in a boolean ink ROI.

    A row is a gutter candidate when both of its ends are paper (a white band
    *inside* a bordered panel is crossed by the side borders, so it is rejected).
    A run is accepted when it is mostly clean (ink <= strict_ink) or when it is
    moderately clean (ink <= relaxed_ink, e.g. a speech bubble bridging the
    gutter) and flanked on both sides by panel-border rows.
    """
    n, m = roi.shape
    if n < 3 * min_len or m < 8:
        return None
    ratio = roi.mean(axis=1)
    e = max(2, int(m * 0.015))
    ends_white = (roi[:, :e].mean(axis=1) < 0.15) & (roi[:, -e:].mean(axis=1) < 0.15)
    strict = (ratio <= strict_ink) & ends_white
    relaxed = (ratio <= relaxed_ink) & ends_white
    edge = max(2, int(n * 0.03))  # ignore runs touching the region edges (margins)
    look = max(3, min_len)

    best: Optional[tuple[int, int]] = None
    i = 0
    while i < n:
        if not relaxed[i]:
            i += 1
            continue
        j = i
        while j < n and relaxed[j]:
            j += 1
        length = j - i
        if i > edge and j < n - edge and length >= min_len:
            clean = strict[i:j].mean() >= 0.6
            before = ratio[max(0, i - look):i]
            after = ratio[j:j + look]
            bordered = before.size > 0 and after.size > 0 and before.max() >= 0.5 and after.max() >= 0.5
            if (clean or bordered) and (best is None or length > best[1] - best[0]):
                best = (i, j)
        i = j
    return best


def _dedupe_contained(boxes: list[DetectedBox], contain_thresh: float = 0.85) -> list[DetectedBox]:
    """Drop boxes that are mostly contained in a larger kept box."""
    boxes = sorted(boxes, key=lambda b: b.area, reverse=True)
    kept: list[DetectedBox] = []
    for b in boxes:
        if b.area <= 0:
            continue
        if any(b.intersection(k) / b.area >= contain_thresh for k in kept):
            continue
        kept.append(b)
    return kept


# =============================================================================
# 2) ML detector adapters (ready to enable)
# =============================================================================
class MagiPanelDetector(PanelDetector):
    """Magi v2 (https://huggingface.co/ragavsachdeva/magiv2).

    Enable: ``pip install torch transformers einops timm shapely pulp scipy`` then
    ``PANEL_DETECTOR_MODE=magi``. First run downloads several GB of weights.
    """

    name = "magi"

    def __init__(self, model_id: str = "ragavsachdeva/magiv2", device: str = "auto"):
        try:
            import torch  # noqa: F401
            from transformers import AutoModel
        except ImportError as e:  # pragma: no cover - optional dependency
            raise RuntimeError(
                "Magi detector requires torch + transformers (see requirements.txt optional block)"
            ) from e
        import torch

        self._torch = torch
        if device == "auto":
            device = "cuda" if torch.cuda.is_available() else "cpu"
        log.info("Loading Magi model %s on %s (first run downloads weights)...", model_id, device)
        self.model = AutoModel.from_pretrained(model_id, trust_remote_code=True).to(device).eval()

    def detect_boxes(self, image_bgr: np.ndarray) -> list[DetectedBox]:
        gray = cv2.cvtColor(image_bgr, cv2.COLOR_BGR2GRAY) if image_bgr.ndim == 3 else image_bgr
        rgb = cv2.cvtColor(gray, cv2.COLOR_GRAY2RGB)  # Magi expects greyscale-as-RGB numpy pages
        with self._torch.no_grad():
            if hasattr(self.model, "do_chapter_wide_prediction"):  # magiv2 API
                results = self.model.do_chapter_wide_prediction(
                    [rgb], {"images": [], "names": []}, use_tqdm=False, do_ocr=False
                )
            else:  # magi v1 API
                results = self.model.predict_detections_and_associations([rgb])
        panels = results[0].get("panels", []) if results else []
        return [DetectedBox(float(p[0]), float(p[1]), float(p[2]), float(p[3])) for p in panels]


class YoloOnnxPanelDetector(PanelDetector):
    """YOLOv8 / YOLOv11 (or end-to-end v10-style) manga panel model in ONNX format.

    Enable: ``pip install onnxruntime``, drop the model at ``YOLO_MODEL_PATH`` and set
    ``PANEL_DETECTOR_MODE=yolo``. Supports outputs ``(1, 4+nc, N)`` (xywh + class
    scores, standard Ultralytics export) and ``(1, N, 6)`` (xyxy, score, class).
    """

    name = "yolo"

    def __init__(self, model_path: str, input_size: int = 640, conf: float = 0.35,
                 iou: float = 0.5, class_id: int = 0):
        try:
            import onnxruntime as ort
        except ImportError as e:  # pragma: no cover - optional dependency
            raise RuntimeError("YOLO detector requires `pip install onnxruntime`") from e
        p = Path(model_path)
        if not p.is_absolute():
            p = Path(__file__).resolve().parent.parent / p
        if not p.exists():
            raise RuntimeError(f"YOLO ONNX model not found at {p}")
        self.session = ort.InferenceSession(str(p), providers=ort.get_available_providers())
        self.input_name = self.session.get_inputs()[0].name
        self.size, self.conf, self.iou, self.class_id = input_size, conf, iou, class_id

    def detect_boxes(self, image_bgr: np.ndarray) -> list[DetectedBox]:
        if image_bgr.ndim == 2:
            image_bgr = cv2.cvtColor(image_bgr, cv2.COLOR_GRAY2BGR)
        h, w = image_bgr.shape[:2]
        s = self.size
        r = min(s / w, s / h)
        nw, nh = round(w * r), round(h * r)
        dx, dy = (s - nw) // 2, (s - nh) // 2
        canvas = np.full((s, s, 3), 114, np.uint8)
        canvas[dy:dy + nh, dx:dx + nw] = cv2.resize(image_bgr, (nw, nh), interpolation=cv2.INTER_LINEAR)
        blob = canvas[:, :, ::-1].transpose(2, 0, 1)[None].astype(np.float32) / 255.0
        out = np.asarray(self.session.run(None, {self.input_name: blob})[0])
        if out.ndim == 3:
            out = out[0]

        if out.shape[0] < out.shape[1]:  # (4+nc, N) Ultralytics v8/v11 -> (N, 4+nc)
            pred, end2end = out.T, False
        else:
            pred, end2end = out, out.shape[1] == 6 and out.shape[0] <= 1000

        if end2end:
            xyxy, scores, cls = pred[:, :4], pred[:, 4], pred[:, 5].astype(int)
            mask = scores >= self.conf
            if self.class_id >= 0:
                mask &= cls == self.class_id
            xyxy, scores = xyxy[mask], scores[mask]
        else:
            cls_scores = pred[:, 4:]
            if 0 <= self.class_id < cls_scores.shape[1]:
                scores = cls_scores[:, self.class_id]
            else:
                scores = cls_scores.max(axis=1)
            mask = scores >= self.conf
            xywh, scores = pred[mask, :4], scores[mask]
            xyxy = np.stack([xywh[:, 0] - xywh[:, 2] / 2, xywh[:, 1] - xywh[:, 3] / 2,
                             xywh[:, 0] + xywh[:, 2] / 2, xywh[:, 1] + xywh[:, 3] / 2], axis=1)

        if len(scores) == 0:
            return []
        # undo letterbox
        xyxy = (xyxy - np.array([dx, dy, dx, dy], dtype=np.float32)) / r
        xyxy[:, [0, 2]] = xyxy[:, [0, 2]].clip(0, w)
        xyxy[:, [1, 3]] = xyxy[:, [1, 3]].clip(0, h)
        rects = [[float(b[0]), float(b[1]), float(b[2] - b[0]), float(b[3] - b[1])] for b in xyxy]
        idx = cv2.dnn.NMSBoxes(rects, [float(x) for x in scores], self.conf, self.iou)
        idx = np.array(idx).flatten().tolist() if len(idx) else []
        return [DetectedBox(*map(float, xyxy[i]), confidence=float(scores[i])) for i in idx]


# =============================================================================
# Detector factory (instances cached: ML models are expensive to load)
# =============================================================================
_detector_lock = threading.Lock()
_detector_cache: dict[str, PanelDetector] = {}
_detector_errors: dict[str, str] = {}


def get_panel_detector(mode: Optional[str] = None, settings: Optional[Settings] = None) -> PanelDetector:
    s = settings or get_settings()
    mode = (mode or s.panel_detector_mode).lower()
    with _detector_lock:
        if mode in _detector_cache:
            return _detector_cache[mode]
        try:
            if mode == "magi":
                det: PanelDetector = MagiPanelDetector(s.magi_model_id, s.magi_device)
            elif mode == "yolo":
                det = YoloOnnxPanelDetector(
                    s.yolo_model_path, s.yolo_input_size, s.yolo_conf_threshold,
                    s.yolo_iou_threshold, s.yolo_panel_class_id,
                )
            else:
                det = OpenCVPanelDetector(s.panel_min_area_ratio)
        except Exception as e:  # graceful fallback keeps the prototype usable
            log.warning("Panel detector '%s' unavailable (%s); falling back to OpenCV.", mode, e)
            _detector_errors[mode] = str(e)
            det = OpenCVPanelDetector(s.panel_min_area_ratio)
            det.name = f"opencv (fallback: {mode} unavailable)"
        _detector_cache[mode] = det
        return det


def detector_error(mode: str) -> Optional[str]:
    return _detector_errors.get(mode)


# =============================================================================
# Reading order: Recursive XY-Cut
# =============================================================================
def _group_along(boxes: Sequence[DetectedBox], axis: str, tol: float) -> list[list[DetectedBox]]:
    """Group boxes into bands separated by gutters along ``axis`` ('y' rows, 'x' cols).

    Two boxes belong to the same band if their projections overlap by more than
    ``max(tol, 0.14 * min(span_a, span_b))`` pixels, so slightly slanted manga
    panel borders do not prevent clean row/column cuts.
    """
    lo = (lambda b: b.y1) if axis == "y" else (lambda b: b.x1)
    hi = (lambda b: b.y2) if axis == "y" else (lambda b: b.x2)
    items = sorted(boxes, key=lo)
    groups: list[list[DetectedBox]] = [[items[0]]]
    cur_hi = hi(items[0])
    cur_span = max(1.0, hi(items[0]) - lo(items[0]))
    for b in items[1:]:
        b_span = max(1.0, hi(b) - lo(b))
        eff_tol = max(tol, 0.14 * min(cur_span, b_span))
        if lo(b) < cur_hi - eff_tol:
            groups[-1].append(b)
            cur_hi = max(cur_hi, hi(b))
            cur_span = max(cur_span, b_span)
        else:
            groups.append([b])
            cur_hi = hi(b)
            cur_span = b_span
    return groups


def xy_cut_order(
    boxes: Sequence[DetectedBox], direction: str = "rtl", tol_ratio: float = 0.02
) -> list[DetectedBox]:
    """Recursive XY-Cut reading order.

    * horizontal gutter -> split into rows, read top to bottom
    * vertical gutter   -> split into columns, read right->left (rtl) or left->right (ltr)
    * no clean cut      -> top-right (rtl) / top-left (ltr) corner fallback: emit the
      box nearest the reading-start corner, then recurse on the rest.
    """
    boxes = list(boxes)
    if len(boxes) <= 1:
        return boxes

    min_x, min_y = min(b.x1 for b in boxes), min(b.y1 for b in boxes)
    max_x, max_y = max(b.x2 for b in boxes), max(b.y2 for b in boxes)
    ext_w, ext_h = max(1.0, max_x - min_x), max(1.0, max_y - min_y)
    min_side = min(min(b.w, b.h) for b in boxes)
    tol_y = min(tol_ratio * ext_h, 0.25 * min_side)
    tol_x = min(tol_ratio * ext_w, 0.25 * min_side)

    rows = _group_along(boxes, "y", tol_y)
    if len(rows) > 1:
        return [b for row in rows for b in xy_cut_order(row, direction, tol_ratio)]

    cols = _group_along(boxes, "x", tol_x)
    if len(cols) > 1:
        if direction == "rtl":
            cols = cols[::-1]
        return [b for col in cols for b in xy_cut_order(col, direction, tol_ratio)]

    # Fallback for overlapping / slanted layouts: corner-distance heuristic
    # Strongly prefer higher panels so a top-left panel always precedes a wider bottom panel.
    def corner_score(b: DetectedBox) -> float:
        dy = (b.y1 - min_y) / ext_h
        dx = (max_x - b.x2) / ext_w if direction == "rtl" else (b.x1 - min_x) / ext_w
        return dy * 3.0 + dx

    first = min(boxes, key=corner_score)
    rest = [b for b in boxes if b is not first]
    return [first] + xy_cut_order(rest, direction, tol_ratio)


# =============================================================================
# Full page pipeline
# =============================================================================
@dataclass
class PanelLayout:
    width: int
    height: int
    is_spread: bool
    detector: str
    boxes: list[DetectedBox] = field(default_factory=list)  # in reading order


def detect_and_order(
    image_bgr: np.ndarray,
    reading_direction: str = "rtl",
    detector: Optional[PanelDetector] = None,
    settings: Optional[Settings] = None,
) -> PanelLayout:
    s = settings or get_settings()
    det = detector or get_panel_detector(settings=s)
    H, W = image_bgr.shape[:2]
    is_spread = W / float(H) > s.spread_aspect_threshold

    if not is_spread:
        ordered = xy_cut_order(det.detect_boxes(image_bgr), reading_direction)
        return PanelLayout(W, H, False, det.name, ordered)

    # ---- double-page spread -------------------------------------------------
    mid = W / 2.0
    margin = 0.03 * W
    full = det.detect_boxes(image_bgr)
    spanning = [b for b in full if b.x1 < mid - margin and b.x2 > mid + margin]

    if spanning:
        # A panel crosses the centre fold: treat the spread as one canvas. The
        # spanning panels create natural horizontal bands for the XY-cut.
        for b in full:
            b.side = "center" if b in spanning else ("right" if (b.x1 + b.x2) / 2 > mid else "left")
        return PanelLayout(W, H, True, det.name, xy_cut_order(full, reading_direction))

    half_w = int(round(mid))
    halves = [("right", half_w, W), ("left", 0, half_w)]
    if reading_direction == "ltr":
        halves.reverse()
    ordered: list[DetectedBox] = []
    for side, x0, x1 in halves:
        sub = image_bgr[:, x0:x1]
        hb = [b.offset(x0, 0) for b in det.detect_boxes(sub)]
        for b in hb:
            b.side = side  # type: ignore[assignment]
        ordered.extend(xy_cut_order(hb, reading_direction))
    return PanelLayout(W, H, True, det.name, ordered)


def padded_box(b: DetectedBox, width: int, height: int, pad_ratio: float) -> tuple[int, int, int, int]:
    px, py = pad_ratio * width, pad_ratio * height
    return (
        int(max(0, np.floor(b.x1 - px))),
        int(max(0, np.floor(b.y1 - py))),
        int(min(width, np.ceil(b.x2 + px))),
        int(min(height, np.ceil(b.y2 + py))),
    )


def run_panel_pipeline(
    image_bgr: np.ndarray,
    reading_direction: str,
    out_dir: Path,
    url_prefix: str,
    settings: Optional[Settings] = None,
    detector: Optional[PanelDetector] = None,
) -> tuple[PanelLayout, list[Panel]]:
    """Detect, order, crop (with padding) and save panels. Returns layout + API models."""
    s = settings or get_settings()
    layout = detect_and_order(image_bgr, reading_direction, detector, s)
    W, H = layout.width, layout.height
    out_dir.mkdir(parents=True, exist_ok=True)

    panels: list[Panel] = []
    for i, b in enumerate(layout.boxes):
        bx = (int(round(b.x1)), int(round(b.y1)), int(round(b.x2)), int(round(b.y2)))
        cx1, cy1, cx2, cy2 = padded_box(b, W, H, s.panel_crop_padding)
        crop = image_bgr[cy1:cy2, cx1:cx2]
        fname = f"panel_{i:02d}.jpg"
        cv2.imwrite(str(out_dir / fname), crop, [cv2.IMWRITE_JPEG_QUALITY, 92])
        panels.append(
            Panel(
                index=i,
                bbox=[round(bx[0] / W, 5), round(bx[1] / H, 5), round(bx[2] / W, 5), round(bx[3] / H, 5)],
                bbox_px=list(bx),
                crop_box_px=[cx1, cy1, cx2, cy2],
                crop_bbox=[round(cx1 / W, 5), round(cy1 / H, 5), round(cx2 / W, 5), round(cy2 / H, 5)],
                side=b.side,
                confidence=round(float(b.confidence), 3),
                crop_url=f"{url_prefix}/{fname}",
            )
        )
    return layout, panels
