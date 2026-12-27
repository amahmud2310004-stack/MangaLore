"""Tests for multi-page CBZ and PDF manga archives."""
import io
import os
import zipfile

os.environ["GEMINI_API_KEY"] = ""
os.environ["VLM_MODE"] = "mock"
os.environ["TTS_MODE"] = "browser"

import cv2  # noqa: E402
import pymupdf  # noqa: E402
from fastapi.testclient import TestClient  # noqa: E402

from services.book_reader import natural_sort_key  # noqa: E402
from services.synthetic import make_demo_story_page, make_page  # noqa: E402


def _make_cbz_bytes() -> bytes:
    buf = io.BytesIO()
    with zipfile.ZipFile(buf, "w", zipfile.ZIP_DEFLATED) as zf:
        # Intentionally out of order + macOS junk to verify natural sort & filtering
        zf.writestr("__MACOSX/._page1.png", b"junk")
        zf.writestr(".DS_Store", b"junk")
        for name, img in [
            ("ch1/page10.png", make_page(seed=10, label=False)),
            ("ch1/page2.png", make_page(seed=2, label=False)),
            ("ch1/page1.png", make_demo_story_page()),
        ]:
            ok, enc = cv2.imencode(".png", img)
            assert ok
            zf.writestr(name, enc.tobytes())
    return buf.getvalue()


def _make_pdf_bytes() -> bytes:
    doc = pymupdf.open()
    for img in [make_demo_story_page(), make_page(seed=4, label=False)]:
        ok, enc = cv2.imencode(".jpg", img)
        assert ok
        page = doc.new_page(width=500, height=750)
        page.insert_image(page.rect, stream=enc.tobytes())
    out = doc.tobytes()
    doc.close()
    return out


def test_natural_sort_key():
    items = ["ch1/page10.jpg", "ch1/page2.jpg", "ch1/page1.jpg"]
    assert sorted(items, key=natural_sort_key) == ["ch1/page1.jpg", "ch1/page2.jpg", "ch1/page10.jpg"]


def test_cbz_upload_and_lazy_page_navigation(tmp_path, monkeypatch):
    from config import get_settings

    get_settings.cache_clear()
    monkeypatch.setenv("STORAGE_DIR", str(tmp_path))
    import importlib
    import main

    importlib.reload(main)
    client = TestClient(main.app)

    r = client.post(
        "/api/books",
        files={"file": ("My_Manga_Vol1.cbz", _make_cbz_bytes(), "application/octet-stream")},
        data={"reading_direction": "rtl"},
    )
    assert r.status_code == 200, r.text
    res = r.json()
    book = res["book"]
    assert book["kind"] == "cbz"
    assert book["page_count"] == 3
    assert book["entries"] == ["ch1/page1.png", "ch1/page2.png", "ch1/page10.png"]
    assert res["page_index"] == 0
    assert len(res["page"]["panels"]) == 6

    # Open page 2 (index 1)
    r2 = client.post(f"/api/books/{book['book_id']}/pages/1")
    assert r2.status_code == 200, r2.text
    p2 = r2.json()["page"]
    assert len(p2["panels"]) == 6
    assert p2["series_id"] == res["page"]["series_id"]

    # Revisiting page 1 (index 0) returns the cached page_id
    r0 = client.post(f"/api/books/{book['book_id']}/pages/0")
    assert r0.status_code == 200
    assert r0.json()["page"]["page_id"] == res["page"]["page_id"]


def test_pdf_upload_and_page_rendering(tmp_path, monkeypatch):
    from config import get_settings

    get_settings.cache_clear()
    monkeypatch.setenv("STORAGE_DIR", str(tmp_path))
    import importlib
    import main

    importlib.reload(main)
    client = TestClient(main.app)

    r = client.post(
        "/api/books",
        files={"file": ("Chapter_01.pdf", _make_pdf_bytes(), "application/pdf")},
        data={"reading_direction": "rtl", "series_id": "custom_series"},
    )
    assert r.status_code == 200, r.text
    res = r.json()
    book = res["book"]
    assert book["kind"] == "pdf"
    assert book["page_count"] == 2
    assert book["series_id"] == "custom_series"
    assert len(res["page"]["panels"]) == 6

    # Render page 2
    r2 = client.post(f"/api/books/{book['book_id']}/pages/1")
    assert r2.status_code == 200, r2.text
    assert len(r2.json()["page"]["panels"]) == 6


def test_local_ocr_reads_exact_dialogue_from_page():
    from models import Panel
    from services.local_ocr import ocr_page_to_scripts
    from services.panel_detector import OpenCVPanelDetector, detect_and_order, padded_box

    img = make_demo_story_page()
    lay = detect_and_order(img, "rtl", OpenCVPanelDetector())
    panels = [
        Panel(
            index=i,
            bbox=[b.x1 / lay.width, b.y1 / lay.height, b.x2 / lay.width, b.y2 / lay.height],
            bbox_px=[int(b.x1), int(b.y1), int(b.x2), int(b.y2)],
            crop_box_px=list(padded_box(b, lay.width, lay.height, 0.03)),
            crop_bbox=[0.0, 0.0, 1.0, 1.0],
        )
        for i, b in enumerate(lay.boxes)
    ]
    scripts = ocr_page_to_scripts(img, panels, "rtl")
    joined = " ".join(ln.text.lower() for ps in scripts for ln in ps.lines)
    assert "storeroom" in joined
    assert "open that door" in joined
    assert "something moving inside" in joined
    assert "never listen" in joined
    assert "shouldn't be in here" in joined
    # Irrelevant hand-lettered SFX ("CREEEAK...") should be an SfxEvent, NOT spoken dialogue
    assert "creeeak" not in joined
    all_cues = [ev.cue for ps in scripts for ev in ps.sfx_events]
    assert "door_creak" in all_cues

    # Japanese katakana SFX classification
    from services.local_ocr import _ja_sfx_cue

    assert _ja_sfx_cue("ドゴォォン") == "explosion"
    assert _ja_sfx_cue("ギィィン") == "sword_clash"
    assert _ja_sfx_cue("ワァァァ") == "crowd_cheer"
    assert _ja_sfx_cue("ゴゴゴ") == "menacing_rumble"
    assert _ja_sfx_cue("ドキッ") == "heartbeat"



