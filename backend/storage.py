"""Tiny JSON-on-disk persistence for pages and per-series casts."""
from __future__ import annotations

import json
import re
import threading
from pathlib import Path
from typing import Optional

from config import get_settings
from models import BookDoc, Cast, PageDoc

_lock = threading.RLock()
_SAFE = re.compile(r"^[A-Za-z0-9_\-]{1,64}$")


def safe_id(value: str) -> str:
    if not _SAFE.match(value or ""):
        raise ValueError("invalid id")
    return value


def root() -> Path:
    return get_settings().storage_dir


def page_dir(page_id: str) -> Path:
    return root() / "pages" / safe_id(page_id)


def book_dir(book_id: str) -> Path:
    return root() / "books" / safe_id(book_id)


def _write_json(path: Path, data: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    tmp = path.with_suffix(".tmp")
    tmp.write_text(data, encoding="utf-8")
    tmp.replace(path)


def save_page(doc: PageDoc) -> None:
    with _lock:
        _write_json(page_dir(doc.page_id) / "page.json", doc.model_dump_json(indent=2))


def load_page(page_id: str) -> Optional[PageDoc]:
    p = page_dir(page_id) / "page.json"
    if not p.exists():
        return None
    with _lock:
        return PageDoc.model_validate_json(p.read_text(encoding="utf-8"))


def save_book(doc: BookDoc) -> None:
    with _lock:
        _write_json(book_dir(doc.book_id) / "book.json", doc.model_dump_json(indent=2))


def load_book(book_id: str) -> Optional[BookDoc]:
    p = book_dir(book_id) / "book.json"
    if not p.exists():
        return None
    with _lock:
        return BookDoc.model_validate_json(p.read_text(encoding="utf-8"))


def cast_path(series_id: str) -> Path:
    return root() / "series" / f"{safe_id(series_id)}.json"


def load_cast(series_id: str) -> Cast:
    p = cast_path(series_id)
    with _lock:
        if p.exists():
            return Cast.model_validate_json(p.read_text(encoding="utf-8"))
    return Cast(series_id=series_id)


def save_cast(cast: Cast) -> None:
    with _lock:
        _write_json(cast_path(cast.series_id), cast.model_dump_json(indent=2))


def delete_cast(series_id: str) -> None:
    with _lock:
        p = cast_path(series_id)
        if p.exists():
            p.unlink()


def dump(obj) -> str:
    return json.dumps(obj, ensure_ascii=False)
