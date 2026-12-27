"""End-to-end API smoke test in mock mode (no API key, no network)."""
import json
import os

os.environ["GEMINI_API_KEY"] = ""
os.environ["VLM_MODE"] = "mock"
os.environ["TTS_MODE"] = "browser"

import cv2  # noqa: E402
from fastapi.testclient import TestClient  # noqa: E402

from services.synthetic import make_page  # noqa: E402


def test_upload_script_cast_roundtrip(tmp_path, monkeypatch):
    from config import get_settings

    get_settings.cache_clear()
    monkeypatch.setenv("STORAGE_DIR", str(tmp_path))
    import importlib

    import main

    importlib.reload(main)
    client = TestClient(main.app)

    health = client.get("/api/health").json()
    assert health["vlm_mode"] == "mock" and health["tts_mode"] == "browser"

    ok, buf = cv2.imencode(".png", make_page(seed=5))
    r = client.post(
        "/api/pages",
        files={"file": ("page.png", buf.tobytes(), "image/png")},
        data={"reading_direction": "rtl", "series_id": "test_series"},
    )
    assert r.status_code == 200, r.text
    page = r.json()
    assert len(page["panels"]) == 6
    p0 = page["panels"][0]
    assert all(0.0 <= v <= 1.0 for v in p0["bbox"])
    assert client.get(p0["crop_url"]).status_code == 200

    events = []
    with client.stream("POST", f"/api/pages/{page['page_id']}/script") as s:
        event = None
        for line in s.iter_lines():
            if line.startswith("event: "):
                event = line[7:]
            elif line.startswith("data: "):
                events.append((event, json.loads(line[6:])))
    names = [e for e, _ in events]
    assert names[0] == "start" and names[-1] == "done" and names.count("panel") == 6
    cast = events[-2][1]["cast"]["members"]
    assert "Kenji" in cast and "Narrator" in cast
    # character-consistent: one voice per character, distinct across characters
    voices = [m["voice_id"] for m in cast.values()]
    assert len(set(voices)) == len(voices)

    r = client.put("/api/series/test_series/cast/Kenji/voice", json={"voice_id": "Orus"})
    assert r.json()["members"]["Kenji"]["voice_id"] == "Orus"

    r = client.patch(f"/api/pages/{page['page_id']}/panels/0/lines/0", json={"text": "Edited!", "intensity": 3})
    line = r.json()["scripts"][0]["lines"][0]
    assert line["text"] == "Edited!" and line["intensity"] == 1.0

    assert client.get(f"/api/pages/{page['page_id']}/audio/0/0").status_code == 409

    # Built-in sample pages (single + spread) and in-place redetect
    s1 = client.post("/api/pages/sample", data={"kind": "single", "reading_direction": "rtl", "series_id": "demo"})
    assert s1.status_code == 200 and len(s1.json()["panels"]) == 6
    s2 = client.post("/api/pages/sample", data={"kind": "spread", "reading_direction": "rtl", "series_id": "demo"})
    assert s2.status_code == 200 and s2.json()["is_spread"] and len(s2.json()["panels"]) == 12
    rd = client.post(f"/api/pages/{s1.json()['page_id']}/redetect", data={"reading_direction": "ltr"})
    assert rd.status_code == 200 and rd.json()["reading_direction"] == "ltr" and len(rd.json()["panels"]) == 6

