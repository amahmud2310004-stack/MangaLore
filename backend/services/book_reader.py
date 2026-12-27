"""Multi-page manga archive reader for CBZ (ZIP) and PDF files."""
from __future__ import annotations

import io
import re
import zipfile
from pathlib import Path

import cv2
import numpy as np
from PIL import Image, ImageOps

IMAGE_EXTS = {".png", ".jpg", ".jpeg", ".webp", ".bmp", ".tif", ".tiff"}
MAX_CBZ_ENTRY_BYTES = 50 * 1024 * 1024
PDF_TARGET_MAX_SIDE = 1900.0


def natural_sort_key(path_str: str) -> list[int | str]:
    """Sort `page2.jpg` before `page10.jpg` while keeping folder hierarchy intact."""
    parts = re.split(r"(\d+)", path_str.replace("\\", "/").lower())
    return [int(p) if p.isdigit() else p for p in parts]


def decode_image_bytes(raw: bytes) -> np.ndarray:
    """Decode PNG/JPG/WebP/BMP/TIFF bytes -> BGR, honouring EXIF orientation and flattening alpha on white."""
    img = Image.open(io.BytesIO(raw))
    img = ImageOps.exif_transpose(img)
    if img.mode in ("RGBA", "LA", "P"):
        img = img.convert("RGBA")
        bg = Image.new("RGBA", img.size, (255, 255, 255, 255))
        img = Image.alpha_composite(bg, img)
    img = img.convert("RGB")
    return cv2.cvtColor(np.asarray(img), cv2.COLOR_RGB2BGR)


def inspect_cbz(path: Path) -> list[str]:
    """Return naturally-sorted image entry names inside a CBZ archive."""
    if not zipfile.is_zipfile(path):
        raise ValueError("File is not a valid CBZ/ZIP archive")
    entries: list[str] = []
    with zipfile.ZipFile(path, "r") as zf:
        for info in zf.infolist():
            if info.is_dir():
                continue
            norm = info.filename.replace("\\", "/")
            segments = [s for s in norm.split("/") if s]
            if not segments:
                continue
            # Skip macOS metadata / hidden files
            if any(s == "__MACOSX" or s.startswith(".") for s in segments):
                continue
            if Path(segments[-1]).suffix.lower() in IMAGE_EXTS:
                entries.append(info.filename)
    entries.sort(key=natural_sort_key)
    if not entries:
        raise ValueError("CBZ archive contains no supported page images (PNG, JPG, WebP)")
    return entries


def extract_cbz_page(path: Path, entry_name: str) -> np.ndarray:
    """Extract and decode a single page image from a CBZ archive."""
    with zipfile.ZipFile(path, "r") as zf:
        info = zf.getinfo(entry_name)
        if info.file_size > MAX_CBZ_ENTRY_BYTES:
            raise ValueError(f"Page image '{entry_name}' exceeds size limit")
        raw = zf.read(info)
    return decode_image_bytes(raw)


def inspect_pdf(path: Path) -> int:
    """Validate a PDF file and return its page count."""
    import pymupdf

    with pymupdf.open(str(path)) as doc:
        if doc.is_encrypted and not doc.authenticate(""):
            raise ValueError("Password-protected PDFs are not supported")
        count = len(doc)
    if count <= 0:
        raise ValueError("PDF contains no pages")
    return count


def render_pdf_page(path: Path, page_index: int) -> np.ndarray:
    """Render a single PDF page to a crisp OpenCV BGR image."""
    import pymupdf

    with pymupdf.open(str(path)) as doc:
        if doc.is_encrypted and not doc.authenticate(""):
            raise ValueError("Password-protected PDFs are not supported")
        if not (0 <= page_index < len(doc)):
            raise IndexError(f"PDF page index {page_index} out of range (0..{len(doc) - 1})")
        page = doc[page_index]
        rect = page.rect
        max_dim = max(1.0, float(rect.width), float(rect.height))
        # Target crisp ~1900px on the longest side so speech bubble OCR is sharp without huge memory
        scale = max(1.0, min(3.0, PDF_TARGET_MAX_SIDE / max_dim))
        pix = page.get_pixmap(matrix=pymupdf.Matrix(scale, scale), alpha=False)
        rgb = np.frombuffer(pix.samples, dtype=np.uint8).reshape(pix.height, pix.width, pix.n)
        if pix.n == 1:
            return cv2.cvtColor(rgb, cv2.COLOR_GRAY2BGR)
        return cv2.cvtColor(rgb[:, :, :3], cv2.COLOR_RGB2BGR)


def slugify_series(title: str, fallback: str) -> str:
    slug = re.sub(r"[^A-Za-z0-9_\-]+", "_", title).strip("_-")[:48]
    return slug or fallback
