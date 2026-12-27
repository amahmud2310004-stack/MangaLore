"""Emotional Manga Voice Reader - FastAPI backend.

Run:  uvicorn main:app --reload --port 8000   (from /backend)
"""
from __future__ import annotations

import logging
import uuid
from datetime import datetime, timezone
from pathlib import Path
from typing import Literal, Optional

import cv2
import numpy as np
from fastapi import FastAPI, File, Form, HTTPException, UploadFile
from fastapi.middleware.cors import CORSMiddleware
from fastapi.responses import FileResponse, StreamingResponse
from fastapi.staticfiles import StaticFiles
from starlette.concurrency import run_in_threadpool

import storage
from config import get_settings
from models import BookDoc, BookOpenResult, Cast, LineEdit, LineType, PageDoc, ReadingDirection, VoiceOverride
from services.book_reader import (
    decode_image_bytes,
    extract_cbz_page,
    inspect_cbz,
    inspect_pdf,
    render_pdf_page,
    slugify_series,
)
from services.panel_detector import detector_error, get_panel_detector, run_panel_pipeline
from services.tts import TTSService
from services.vlm_script import ScriptGenerator
from services.voice_casting import GEMINI_VOICES, ensure_member, find_member, voices_catalog

logging.basicConfig(level=logging.INFO, format="%(asctime)s %(levelname)s %(name)s: %(message)s")
log = logging.getLogger("manga-reader")

settings = get_settings()
app = FastAPI(title="Emotional Manga Voice Reader", version="0.1.0")
app.add_middleware(
    CORSMiddleware,
    allow_origins=settings.cors_origin_list,
    allow_credentials=False,
    allow_methods=["*"],
    allow_headers=["*"],
)
app.mount("/files", StaticFiles(directory=str(settings.storage_dir)), name="files")

tts_service = TTSService(settings)
ALLOWED_TYPES = {"image/png", "image/jpeg", "image/jpg", "image/webp"}
ALLOWED_IMAGE_EXTS = {".png", ".jpg", ".jpeg", ".webp"}


# ----------------------------------------------------------------------------- helpers
def _decode_image(raw: bytes) -> np.ndarray:
    """Decode PNG/JPG/WebP -> BGR, honouring EXIF orientation and flattening alpha on white."""
    try:
        return decode_image_bytes(raw)
    except Exception as e:
        raise HTTPException(400, f"Could not decode image: {e}") from e


def _create_page_from_bgr(
    image: np.ndarray,
    filename: str,
    reading_direction: ReadingDirection,
    series: str,
) -> PageDoc:
    page_id = uuid.uuid4().hex[:12]
    pdir = storage.page_dir(page_id)
    pdir.mkdir(parents=True, exist_ok=True)
    cv2.imwrite(str(pdir / "page.jpg"), image, [cv2.IMWRITE_JPEG_QUALITY, 95])
    layout, panels = run_panel_pipeline(
        image, reading_direction, pdir / "panels", f"/files/pages/{page_id}/panels", settings
    )
    doc = PageDoc(
        page_id=page_id,
        series_id=series,
        filename=filename,
        width=layout.width,
        height=layout.height,
        reading_direction=reading_direction,
        is_spread=layout.is_spread,
        detector=layout.detector,
        image_url=f"/files/pages/{page_id}/page.jpg",
        panels=panels,
        created_at=datetime.now(timezone.utc).isoformat(),
    )
    storage.save_page(doc)
    return doc


def _get_book(book_id: str) -> BookDoc:
    try:
        doc = storage.load_book(book_id)
    except ValueError:
        raise HTTPException(400, "invalid book id")
    if not doc:
        raise HTTPException(404, "book not found")
    return doc


def _get_page(page_id: str) -> PageDoc:
    try:
        doc = storage.load_page(page_id)
    except ValueError:
        raise HTTPException(400, "invalid page id")
    if not doc:
        raise HTTPException(404, "page not found")
    return doc


def _sse(event: str, payload) -> str:
    return f"event: {event}\ndata: {storage.dump(payload)}\n\n"


def _cast_json(cast: Cast) -> dict:
    return cast.model_dump(mode="json")


# ----------------------------------------------------------------------------- meta
@app.get("/api/health")
def health():
    mode = settings.panel_detector_mode
    det = get_panel_detector(settings=settings)
    return {
        "status": "ok",
        "panel_detector": det.name,
        "panel_detector_requested": mode,
        "panel_detector_error": detector_error(mode),
        "vlm_mode": settings.effective_vlm_mode,
        "vlm_model": (
            settings.gemini_model
            if settings.effective_vlm_mode == "gemini"
            else ("pp-ocrv5-en" if settings.effective_vlm_mode == "ocr" else "mock")
        ),
        "tts_mode": tts_service.mode,
        "tts_model": (
            settings.gemini_tts_model
            if tts_service.mode == "gemini"
            else (
                "kokoro-82m-anime"
                if tts_service.mode == "kokoro"
                else ("azure-edge-neural" if tts_service.mode == "edge" else "web-speech-api")
            )
        ),
    }


@app.get("/api/voices")
def voices():
    return voices_catalog()


# ----------------------------------------------------------------------------- Step A: upload + panels
@app.post("/api/pages", response_model=PageDoc)
async def upload_page(
    file: UploadFile = File(...),
    reading_direction: Literal["rtl", "ltr"] = Form("rtl"),
    series_id: Optional[str] = Form(None),
):
    ext = Path(file.filename or "").suffix.lower()
    if file.content_type not in ALLOWED_TYPES and ext not in ALLOWED_IMAGE_EXTS:
        raise HTTPException(415, f"Unsupported type {file.content_type}; use PNG, JPG or WebP")
    raw = await file.read()
    if len(raw) > settings.max_upload_mb * 1024 * 1024:
        raise HTTPException(413, f"File larger than {settings.max_upload_mb} MB")

    series = series_id or "default"
    try:
        storage.safe_id(series)
    except ValueError:
        raise HTTPException(400, "invalid series_id")

    image = _decode_image(raw)
    doc = await run_in_threadpool(_create_page_from_bgr, image, file.filename or "page", reading_direction, series)
    log.info("Page %s: %d panels (%s, spread=%s)", doc.page_id, len(doc.panels), doc.detector, doc.is_spread)
    return doc


# ----------------------------------------------------------------------------- Multi-page books (PDF / CBZ)
def _open_book_page_sync(book: BookDoc, page_index: int, direction: ReadingDirection) -> PageDoc:
    if not (0 <= page_index < book.page_count):
        raise HTTPException(404, f"page_index {page_index} out of range (0..{book.page_count - 1})")

    cached_id = book.page_ids.get(page_index)
    if cached_id:
        existing = storage.load_page(cached_id)
        if existing and existing.reading_direction == direction:
            return existing
        if existing and existing.reading_direction != direction:
            # Re-order existing page in place for the new reading direction
            pdir = storage.page_dir(existing.page_id)
            img = cv2.imread(str(pdir / "page.jpg"))
            if img is not None:
                layout, panels = run_panel_pipeline(
                    img, direction, pdir / "panels", f"/files/pages/{existing.page_id}/panels", settings
                )
                existing.reading_direction = direction
                existing.is_spread = layout.is_spread
                existing.detector = layout.detector
                existing.panels = panels
                existing.scripts = []
                existing.script_status = "none"
                storage.save_page(existing)
                return existing

    src = storage.book_dir(book.book_id) / f"source.{book.kind}"
    if not src.exists():
        raise HTTPException(404, "book source archive missing")
    try:
        if book.kind == "cbz":
            entry = book.entries[page_index]
            image = extract_cbz_page(src, entry)
            page_name = f"{book.title} — p.{page_index + 1}"
        else:
            image = render_pdf_page(src, page_index)
            page_name = f"{book.title} — p.{page_index + 1}"
    except Exception as e:
        raise HTTPException(400, f"Failed to extract page {page_index + 1}: {e}") from e

    doc = _create_page_from_bgr(image, page_name, direction, book.series_id)
    book.page_ids[page_index] = doc.page_id
    book.reading_direction = direction
    storage.save_book(book)
    return doc


@app.post("/api/books", response_model=BookOpenResult)
async def upload_book(
    file: UploadFile = File(...),
    reading_direction: Literal["rtl", "ltr"] = Form("rtl"),
    series_id: Optional[str] = Form(None),
):
    """Upload a multi-page manga archive (.cbz or .pdf), index its pages, and return page 1 ready to read."""
    filename = file.filename or "manga"
    ext = Path(filename).suffix.lower()
    if ext == ".cbz" or file.content_type in ("application/x-cbz", "application/vnd.comicbook+zip"):
        kind: Literal["cbz", "pdf"] = "cbz"
    elif ext == ".pdf" or file.content_type == "application/pdf":
        kind = "pdf"
    else:
        raise HTTPException(415, "Unsupported archive format; upload a .pdf or .cbz file")

    book_id = uuid.uuid4().hex[:12]
    bdir = storage.book_dir(book_id)
    bdir.mkdir(parents=True, exist_ok=True)
    src = bdir / f"source.{kind}"

    max_bytes = settings.max_book_upload_mb * 1024 * 1024
    total = 0
    try:
        with src.open("wb") as out:
            while True:
                chunk = await file.read(1024 * 1024)
                if not chunk:
                    break
                total += len(chunk)
                if total > max_bytes:
                    raise HTTPException(413, f"Archive larger than {settings.max_book_upload_mb} MB")
                out.write(chunk)
    except HTTPException:
        src.unlink(missing_ok=True)
        raise

    try:
        if kind == "cbz":
            entries = await run_in_threadpool(inspect_cbz, src)
            page_count = len(entries)
        else:
            entries = []
            page_count = await run_in_threadpool(inspect_pdf, src)
    except Exception as e:
        src.unlink(missing_ok=True)
        raise HTTPException(400, str(e)) from e

    title = Path(filename).stem or "Manga"
    if series_id and series_id.strip() and series_id.strip() != "default":
        series = series_id.strip()
        try:
            storage.safe_id(series)
        except ValueError:
            raise HTTPException(400, "invalid series_id")
    else:
        series = slugify_series(title, f"book_{book_id}")

    book = BookDoc(
        book_id=book_id,
        series_id=series,
        title=title,
        filename=filename,
        kind=kind,
        page_count=page_count,
        reading_direction=reading_direction,
        entries=entries,
        created_at=datetime.now(timezone.utc).isoformat(),
    )
    storage.save_book(book)

    first_page = await run_in_threadpool(_open_book_page_sync, book, 0, reading_direction)
    log.info("Book %s (%s): %d pages, series=%s", book_id, kind, page_count, series)
    return BookOpenResult(book=book, page_index=0, page=first_page)


@app.get("/api/books/{book_id}", response_model=BookDoc)
def get_book(book_id: str):
    return _get_book(book_id)


@app.post("/api/books/{book_id}/pages/{page_index}", response_model=BookOpenResult)
async def open_book_page(
    book_id: str,
    page_index: int,
    reading_direction: Optional[Literal["rtl", "ltr"]] = Form(None),
):
    """Extract (or load cached) page `page_index` (0-based) from an uploaded PDF/CBZ book."""
    book = _get_book(book_id)
    direction: ReadingDirection = reading_direction or book.reading_direction
    page = await run_in_threadpool(_open_book_page_sync, book, page_index, direction)
    return BookOpenResult(book=book, page_index=page_index, page=page)


@app.post("/api/pages/sample", response_model=PageDoc)
async def load_sample_page(
    kind: Literal["single", "spread"] = Form("single"),
    reading_direction: Literal["rtl", "ltr"] = Form("rtl"),
    series_id: Optional[str] = Form(None),
):
    """Generate and process a built-in demo manga page (or double-page spread) for instant testing."""
    from starlette.concurrency import run_in_threadpool
    from services.synthetic import make_demo_spread, make_demo_story_page

    series = series_id or "default"
    try:
        storage.safe_id(series)
    except ValueError:
        raise HTTPException(400, "invalid series_id")

    image = await run_in_threadpool(make_demo_spread if kind == "spread" else make_demo_story_page)
    page_id = uuid.uuid4().hex[:12]
    pdir = storage.page_dir(page_id)
    pdir.mkdir(parents=True, exist_ok=True)
    cv2.imwrite(str(pdir / "page.jpg"), image, [cv2.IMWRITE_JPEG_QUALITY, 95])

    layout, panels = await run_in_threadpool(
        run_panel_pipeline, image, reading_direction, pdir / "panels",
        f"/files/pages/{page_id}/panels", settings,
    )
    doc = PageDoc(
        page_id=page_id,
        series_id=series,
        filename="sample_spread.png" if kind == "spread" else "sample_manga_page.png",
        width=layout.width,
        height=layout.height,
        reading_direction=reading_direction,
        is_spread=layout.is_spread,
        detector=layout.detector,
        image_url=f"/files/pages/{page_id}/page.jpg",
        panels=panels,
        created_at=datetime.now(timezone.utc).isoformat(),
    )
    storage.save_page(doc)
    log.info("Sample page %s (%s): %d panels", page_id, kind, len(panels))
    return doc


@app.post("/api/pages/{page_id}/redetect", response_model=PageDoc)
async def redetect_page(page_id: str, reading_direction: Literal["rtl", "ltr"] = Form("rtl")):
    """Re-run panel ordering & padded cropping on an uploaded page with a new reading direction."""
    from starlette.concurrency import run_in_threadpool

    doc = _get_page(page_id)
    pdir = storage.page_dir(page_id)
    img_path = pdir / "page.jpg"
    if not img_path.exists():
        raise HTTPException(404, "page image missing")
    image = cv2.imread(str(img_path))
    if image is None:
        raise HTTPException(500, "failed to read page image")

    layout, panels = await run_in_threadpool(
        run_panel_pipeline, image, reading_direction, pdir / "panels",
        f"/files/pages/{page_id}/panels", settings,
    )
    doc.reading_direction = reading_direction
    doc.is_spread = layout.is_spread
    doc.detector = layout.detector
    doc.panels = panels
    doc.scripts = []
    doc.script_status = "none"
    storage.save_page(doc)
    return doc


@app.get("/api/pages/{page_id}", response_model=PageDoc)
def get_page(page_id: str):
    return _get_page(page_id)


# ----------------------------------------------------------------------------- Step B: VLM script (SSE)
@app.post("/api/pages/{page_id}/script")
def generate_script(page_id: str):
    """Stream the emotion-tagged script panel-by-panel as Server-Sent Events.

    events: ``start`` -> ``panel`` (x N, includes cast updates) -> ``done`` | ``error``
    """
    doc = _get_page(page_id)
    try:
        gen = ScriptGenerator(settings)
    except Exception as e:
        raise HTTPException(500, str(e))

    def stream():
        cast = storage.load_cast(doc.series_id)
        doc.scripts = []
        doc.script_status = "running"
        doc.vlm_mode = gen.mode
        storage.save_page(doc)
        yield _sse("start", {"panels": len(doc.panels), "vlm_mode": gen.mode, "cast": _cast_json(cast)})
        pdir = storage.page_dir(page_id)
        paths = [pdir / "panels" / f"panel_{p.index:02d}.jpg" for p in doc.panels]
        errors = 0
        try:
            for ps, new_names, err in gen.iter_page(
                paths, doc.reading_direction, cast, page_image_path=pdir / "page.jpg", panels=doc.panels
            ):
                errors += 1 if err else 0
                doc.scripts.append(ps)
                storage.save_page(doc)
                storage.save_cast(cast)
                yield _sse("panel", {
                    "script": ps.model_dump(mode="json"),
                    "new_cast": new_names,
                    "cast": _cast_json(cast),
                    "error": err,
                })
            doc.script_status = "done" if errors < max(1, len(doc.panels)) else "error"
            storage.save_page(doc)
            yield _sse("done", {"page": doc.model_dump(mode="json"), "errors": errors})
        except Exception as e:  # pragma: no cover
            log.exception("script stream failed")
            doc.script_status = "error"
            storage.save_page(doc)
            yield _sse("error", {"message": str(e)})

    return StreamingResponse(stream(), media_type="text/event-stream",
                             headers={"Cache-Control": "no-cache", "X-Accel-Buffering": "no"})


@app.patch("/api/pages/{page_id}/panels/{panel_index}/lines/{line_index}", response_model=PageDoc)
def edit_line(page_id: str, panel_index: int, line_index: int, edit: LineEdit):
    doc = _get_page(page_id)
    script = next((s for s in doc.scripts if s.panel_index == panel_index), None)
    if not script or not (0 <= line_index < len(script.lines)):
        raise HTTPException(404, "line not found")
    line = script.lines[line_index]
    data = edit.model_dump(exclude_none=True)
    if "intensity" in data:
        data["intensity"] = min(1.0, max(0.0, data["intensity"]))
    for k, v in data.items():
        setattr(line, k, v)
    if edit.speaker:
        cast = storage.load_cast(doc.series_id)
        ensure_member(cast, edit.speaker, line.speaker_archetype, panel_index)
        storage.save_cast(cast)
    storage.save_page(doc)
    return doc


# ----------------------------------------------------------------------------- cast
@app.get("/api/series/{series_id}/cast")
def get_cast(series_id: str):
    try:
        return _cast_json(storage.load_cast(series_id))
    except ValueError:
        raise HTTPException(400, "invalid series id")


@app.put("/api/series/{series_id}/cast/{name}/voice")
def set_voice(series_id: str, name: str, body: VoiceOverride):
    if body.voice_id not in GEMINI_VOICES:
        raise HTTPException(400, "unknown voice")
    cast = storage.load_cast(series_id)
    member = find_member(cast, name)
    if not member:
        raise HTTPException(404, "character not in cast")
    member.voice_id = body.voice_id
    member.voice_locked = True
    storage.save_cast(cast)
    return _cast_json(cast)


@app.delete("/api/series/{series_id}/cast")
def reset_cast(series_id: str):
    storage.delete_cast(series_id)
    return {"ok": True}


# ----------------------------------------------------------------------------- TTS
@app.get("/api/pages/{page_id}/audio/{panel_index}/{line_index}")
async def line_audio(page_id: str, panel_index: int, line_index: int):
    if not tts_service.enabled:
        raise HTTPException(409, "Server TTS disabled; use browser speech")
    doc = _get_page(page_id)
    script = next((s for s in doc.scripts if s.panel_index == panel_index), None)
    if not script or not (0 <= line_index < len(script.lines)):
        raise HTTPException(404, "line not found")
    line = script.lines[line_index]
    cast = storage.load_cast(doc.series_id)
    member, created = ensure_member(cast, line.speaker, line.speaker_archetype, panel_index)
    if created:
        storage.save_cast(cast)
    try:
        path, media_type = await tts_service.synthesize_async(
            line, member, storage.page_dir(page_id) / "audio", script.panel_mood
        )
    except Exception as e:
        log.warning("TTS failed: %s", e)
        raise HTTPException(502, f"TTS failed: {e}")
    return FileResponse(path, media_type=media_type, headers={"Cache-Control": "public, max-age=86400"})


@app.get("/api/voices/{voice_id}/preview")
async def preview_voice(voice_id: str):
    if not tts_service.enabled:
        raise HTTPException(409, "Server TTS disabled")
    if voice_id not in GEMINI_VOICES:
        raise HTTPException(400, "unknown voice")
    try:
        path, media_type = await tts_service.preview_voice_async(voice_id, storage.root() / "voice_previews")
    except Exception as e:
        log.warning("Voice preview failed: %s", e)
        raise HTTPException(502, f"Voice preview failed: {e}")
    return FileResponse(path, media_type=media_type, headers={"Cache-Control": "public, max-age=86400"})


@app.get("/")
def root():
    return {"app": "Emotional Manga Voice Reader API", "docs": "/docs", "health": "/api/health",
            "line_types": [t.value for t in LineType]}
