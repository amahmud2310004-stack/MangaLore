"""Synthetic manga-page generator used by tests and `python scripts/make_sample_pages.py`."""
from __future__ import annotations

import random

import cv2
import numpy as np

# Classic 6-panel manga layout on a 1000x1500 page. Listed in expected RTL order.
LAYOUT_RTL = [
    (40, 40, 960, 400),     # 0 wide establishing shot
    (510, 430, 960, 800),   # 1 middle-right
    (40, 430, 490, 800),    # 2 middle-left
    (600, 830, 960, 1460),  # 3 tall right
    (40, 830, 570, 1130),   # 4 bottom-left top
    (40, 1160, 570, 1460),  # 5 bottom-left bottom
]


def _scribble(img: np.ndarray, box: tuple[int, int, int, int], rng: random.Random) -> None:
    x1, y1, x2, y2 = box
    for _ in range(14):
        p1 = (rng.randint(x1 + 10, x2 - 10), rng.randint(y1 + 10, y2 - 10))
        p2 = (rng.randint(x1 + 10, x2 - 10), rng.randint(y1 + 10, y2 - 10))
        cv2.line(img, p1, p2, (40, 40, 40), rng.randint(1, 3))
    for _ in range(3):
        c = (rng.randint(x1 + 40, x2 - 40), rng.randint(y1 + 40, y2 - 40))
        cv2.circle(img, c, rng.randint(10, 35), (20, 20, 20), -1 if rng.random() < 0.4 else 2)
    # screentone-ish shading block
    sx, sy = rng.randint(x1 + 5, (x1 + x2) // 2), rng.randint(y1 + 5, (y1 + y2) // 2)
    for yy in range(sy, min(y2 - 5, sy + 80), 6):
        for xx in range(sx, min(x2 - 5, sx + 120), 6):
            cv2.circle(img, (xx, yy), 1, (90, 90, 90), -1)


def make_page(seed: int = 0, overflow_bubble: bool = True, label: bool = True) -> np.ndarray:
    rng = random.Random(seed)
    img = np.full((1500, 1000, 3), 255, np.uint8)
    for i, b in enumerate(LAYOUT_RTL):
        _scribble(img, b, rng)
        cv2.rectangle(img, (b[0], b[1]), (b[2], b[3]), (0, 0, 0), 4)
        if label:
            cv2.putText(img, str(i + 1), (b[2] - 60, b[1] + 60), cv2.FONT_HERSHEY_SIMPLEX, 1.6, (0, 0, 0), 4)
    if overflow_bubble:
        # white speech bubble crossing the vertical gutter between panels 1 and 2
        cv2.ellipse(img, (500, 520), (90, 45), 0, 0, 360, (255, 255, 255), -1)
        cv2.ellipse(img, (500, 520), (90, 45), 0, 0, 360, (0, 0, 0), 3)
        cv2.putText(img, "WAIT!", (445, 532), cv2.FONT_HERSHEY_SIMPLEX, 1.0, (0, 0, 0), 3)
    return img


def make_spread(seed: int = 0) -> np.ndarray:
    """Two pages side by side (2000x1500). RTL reads the right page first."""
    right = make_page(seed, overflow_bubble=False)
    left = make_page(seed + 1, overflow_bubble=False)
    return np.concatenate([left, right], axis=1)


def _draw_bubble(
    img: np.ndarray,
    center: tuple[int, int],
    axes: tuple[int, int],
    lines: list[str],
    jagged: bool = False,
    caption: bool = False,
) -> None:
    cx, cy = center
    rx, ry = axes
    if caption:
        cv2.rectangle(img, (cx - rx, cy - ry), (cx + rx, cy + ry), (255, 255, 255), -1)
        cv2.rectangle(img, (cx - rx, cy - ry), (cx + rx, cy + ry), (0, 0, 0), 3)
    elif jagged:
        pts = []
        n = 28
        for i in range(n):
            ang = 2 * np.pi * i / n
            mult = 1.15 if i % 2 == 0 else 0.88
            pts.append([int(cx + rx * mult * np.cos(ang)), int(cy + ry * mult * np.sin(ang))])
        arr = np.array(pts, np.int32)
        cv2.fillPoly(img, [arr], (255, 255, 255))
        cv2.polylines(img, [arr], True, (0, 0, 0), 3)
    else:
        cv2.ellipse(img, center, axes, 0, 0, 360, (255, 255, 255), -1)
        cv2.ellipse(img, center, axes, 0, 0, 360, (0, 0, 0), 3)

    font = cv2.FONT_HERSHEY_DUPLEX
    scale = 0.62
    line_h = 26
    start_y = cy - ((len(lines) - 1) * line_h) // 2 + 7
    for idx, txt in enumerate(lines):
        (tw, _), _ = cv2.getTextSize(txt, font, scale, 1)
        cv2.putText(img, txt, (cx - tw // 2, start_y + idx * line_h), font, scale, (15, 15, 15), 2, cv2.LINE_AA)


def _draw_character(img: np.ndarray, cx: int, cy: int, scale: float, alarmed: bool = False) -> None:
    r = int(42 * scale)
    # shoulders
    cv2.ellipse(img, (cx, cy + int(78 * scale)), (int(70 * scale), int(48 * scale)), 0, 180, 360, (35, 35, 35), -1)
    # head
    cv2.circle(img, (cx, cy), r, (245, 245, 245), -1)
    cv2.circle(img, (cx, cy), r, (15, 15, 15), 3)
    # spiky hair
    hair = np.array([
        [cx - r, cy - r // 4], [cx - int(r * 1.1), cy - r], [cx - r // 2, cy - int(r * 1.35)],
        [cx, cy - int(r * 1.1)], [cx + r // 2, cy - int(r * 1.4)], [cx + int(r * 1.1), cy - r // 2],
        [cx + r, cy - r // 4], [cx + r // 2, cy - r // 2], [cx - r // 2, cy - r // 2],
    ], np.int32)
    cv2.fillPoly(img, [hair], (25, 25, 25))
    # eyes & mouth
    cv2.circle(img, (cx - r // 3, cy), max(3, int(5 * scale)), (10, 10, 10), -1)
    cv2.circle(img, (cx + r // 3, cy), max(3, int(5 * scale)), (10, 10, 10), -1)
    if alarmed:
        cv2.ellipse(img, (cx, cy + r // 2), (int(12 * scale), int(15 * scale)), 0, 0, 360, (20, 20, 20), 2)
    else:
        cv2.line(img, (cx - r // 4, cy + r // 2), (cx + r // 4, cy + r // 2), (20, 20, 20), 2)


def make_demo_story_page() -> np.ndarray:
    """Rich 6-panel manga page with readable dialogue, bubbles, and artwork for instant demos."""
    img = np.full((1500, 1000, 3), 255, np.uint8)
    panels = LAYOUT_RTL

    # Panel 0: wide hallway establishing shot + narration caption
    x1, y1, x2, y2 = panels[0]
    p = img[y1:y2, x1:x2]
    pw, ph = x2 - x1, y2 - y1
    p[:] = (236, 236, 240)
    cx, cy = pw // 2, ph // 2 + 20
    for corner in [(0, 0), (pw, 0), (0, ph), (pw, ph)]:
        cv2.line(p, corner, (cx, cy), (120, 120, 128), 2)
    cv2.rectangle(p, (cx - 65, cy - 110), (cx + 65, ph), (40, 40, 46), -1)
    cv2.rectangle(p, (cx - 65, cy - 110), (cx + 65, ph), (10, 10, 10), 4)
    cv2.circle(p, (cx + 42, cy + 15), 8, (220, 220, 220), -1)
    _draw_bubble(p, (pw - 205, 85), (175, 55), ["THE OLD STOREROOM", "HAD BEEN LOCKED", "FOR TEN YEARS."], caption=True)
    cv2.rectangle(img, (x1, y1), (x2, y2), (0, 0, 0), 5)

    # Panel 1 (middle-right): Kenji alarmed, jagged scream bubble + clipped speed lines
    x1, y1, x2, y2 = panels[1]
    p = img[y1:y2, x1:x2]
    pw, ph = x2 - x1, y2 - y1
    p[:] = (244, 244, 247)
    for ang in np.linspace(0, 2 * np.pi, 24, endpoint=False):
        p_out = (int(pw / 2 + 280 * np.cos(ang)), int(ph / 2 + 220 * np.sin(ang)))
        p_in = (int(pw / 2 + 120 * np.cos(ang)), int(ph / 2 + 95 * np.sin(ang)))
        cv2.line(p, p_in, p_out, (150, 150, 155), 1)
    _draw_character(p, 135, ph - 115, 1.3, alarmed=True)
    _draw_bubble(p, (pw - 135, 95), (122, 65), ["WAIT--DON'T", "OPEN THAT", "DOOR!"], jagged=True)
    cv2.rectangle(img, (x1, y1), (x2, y2), (0, 0, 0), 5)

    # Panel 2 (middle-left): Aiko defiant
    x1, y1, x2, y2 = panels[2]
    p = img[y1:y2, x1:x2]
    pw, ph = x2 - x1, y2 - y1
    p[:] = (242, 242, 246)
    _draw_character(p, pw - 125, ph - 110, 1.22, alarmed=False)
    _draw_bubble(p, (160, 95), (142, 65), ["Too late! I heard", "something moving", "inside."])
    cv2.rectangle(img, (x1, y1), (x2, y2), (0, 0, 0), 5)

    # Panel 3 (tall right): Door cracking open + SFX
    x1, y1, x2, y2 = panels[3]
    p = img[y1:y2, x1:x2]
    pw, ph = x2 - x1, y2 - y1
    p[:] = (30, 30, 36)
    poly = np.array([[120, 60], [pw - 40, 60], [pw - 20, ph - 20], [70, ph - 20]], np.int32)
    cv2.fillPoly(p, [poly], (235, 235, 240))
    cv2.putText(p, "CREEEAK...", (22, 175), cv2.FONT_HERSHEY_DUPLEX, 1.25, (255, 255, 255), 6, cv2.LINE_AA)
    cv2.putText(p, "CREEEAK...", (22, 175), cv2.FONT_HERSHEY_DUPLEX, 1.25, (15, 15, 15), 2, cv2.LINE_AA)
    cv2.rectangle(img, (x1, y1), (x2, y2), (0, 0, 0), 5)

    # Panel 4 (bottom-left top): Kenji thought bubble
    x1, y1, x2, y2 = panels[4]
    p = img[y1:y2, x1:x2]
    pw, ph = x2 - x1, y2 - y1
    p[:] = (247, 247, 250)
    _draw_character(p, pw - 115, ph - 85, 1.0, alarmed=True)
    _draw_bubble(p, (180, 115), (158, 65), ["(Why does she", "never listen", "to me...?)"])
    cv2.rectangle(img, (x1, y1), (x2, y2), (0, 0, 0), 5)

    # Panel 5 (bottom-left bottom): Silhouette + stern voice
    x1, y1, x2, y2 = panels[5]
    p = img[y1:y2, x1:x2]
    pw, ph = x2 - x1, y2 - y1
    p[:] = (55, 55, 62)
    cv2.circle(p, (120, 130), 50, (12, 12, 16), -1)
    cv2.ellipse(p, (120, ph), (100, 110), 0, 180, 360, (12, 12, 16), -1)
    cv2.circle(p, (102, 125), 6, (255, 255, 255), -1)
    cv2.circle(p, (138, 125), 6, (255, 255, 255), -1)
    _draw_bubble(p, (pw - 175, 135), (152, 65), ["You kids shouldn't", "be in here."])
    cv2.rectangle(img, (x1, y1), (x2, y2), (0, 0, 0), 5)

    return img


def make_demo_spread() -> np.ndarray:
    """Double-page demo spread (right half story page + left half continuation)."""
    right = make_demo_story_page()
    left = make_page(seed=17, overflow_bubble=False, label=False)
    return np.concatenate([left, right], axis=1)

