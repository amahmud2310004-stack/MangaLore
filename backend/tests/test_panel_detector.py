from services.panel_detector import (
    DetectedBox,
    OpenCVPanelDetector,
    detect_and_order,
    padded_box,
    xy_cut_order,
)
from services.synthetic import LAYOUT_RTL, make_page, make_spread


def _iou(a, b):
    ix = max(0, min(a[2], b[2]) - max(a[0], b[0]))
    iy = max(0, min(a[3], b[3]) - max(a[1], b[1]))
    inter = ix * iy
    ua = (a[2] - a[0]) * (a[3] - a[1]) + (b[2] - b[0]) * (b[3] - b[1]) - inter
    return inter / ua


def _match_order(boxes, expected):
    order = []
    for b in boxes:
        ious = [_iou((b.x1, b.y1, b.x2, b.y2), e) for e in expected]
        best = max(range(len(expected)), key=lambda i: ious[i])
        assert ious[best] > 0.85, f"box {b} matched nothing well ({ious[best]:.2f})"
        order.append(best)
    return order


def test_opencv_detects_six_panels_in_rtl_order():
    page = make_page(seed=1)
    layout = detect_and_order(page, "rtl", OpenCVPanelDetector())
    assert len(layout.boxes) == 6
    assert _match_order(layout.boxes, LAYOUT_RTL) == [0, 1, 2, 3, 4, 5]
    assert not layout.is_spread


def test_ltr_order_mirrors_columns():
    page = make_page(seed=2)
    layout = detect_and_order(page, "ltr", OpenCVPanelDetector())
    # LTR: wide, mid-left, mid-right, (left column top, left column bottom), tall right
    assert _match_order(layout.boxes, LAYOUT_RTL) == [0, 2, 1, 4, 5, 3]


def test_double_page_spread_right_half_first():
    spread = make_spread(seed=3)
    layout = detect_and_order(spread, "rtl", OpenCVPanelDetector())
    assert layout.is_spread
    assert len(layout.boxes) == 12
    assert all(b.side == "right" for b in layout.boxes[:6])
    assert all(b.side == "left" for b in layout.boxes[6:])
    right_expected = [(x1 + 1000, y1, x2 + 1000, y2) for (x1, y1, x2, y2) in LAYOUT_RTL]
    assert _match_order(layout.boxes[:6], right_expected) == [0, 1, 2, 3, 4, 5]


def test_xy_cut_corner_fallback_for_overlapping_panels():
    # Two slanted panels overlapping heavily on both axes -> corner fallback.
    a = DetectedBox(0, 0, 600, 500)      # top-left
    b = DetectedBox(400, 0, 1000, 450)   # top-right (overlaps a in x and y)
    c = DetectedBox(0, 520, 1000, 900)   # bottom band
    assert xy_cut_order([a, b, c], "rtl") == [b, a, c]
    assert xy_cut_order([a, b, c], "ltr") == [a, b, c]


def test_padding_is_clamped():
    box = DetectedBox(5, 5, 995, 1495)
    assert padded_box(box, 1000, 1500, 0.03) == (0, 0, 1000, 1500)
    inner = DetectedBox(100, 100, 200, 200)
    assert padded_box(inner, 1000, 1000, 0.03) == (70, 70, 230, 230)
