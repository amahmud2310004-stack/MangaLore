"""Centralised runtime configuration (env vars / backend/.env)."""
from __future__ import annotations

from functools import lru_cache
from pathlib import Path
from typing import Literal

from pydantic_settings import BaseSettings, SettingsConfigDict

BACKEND_DIR = Path(__file__).resolve().parent


class Settings(BaseSettings):
    model_config = SettingsConfigDict(
        env_file=BACKEND_DIR / ".env", env_file_encoding="utf-8", extra="ignore"
    )

    # --- Gemini ---
    gemini_api_key: str = ""
    gemini_model: str = "gemini-2.5-flash"
    gemini_tts_model: str = "gemini-2.5-flash-preview-tts"

    # --- Pipeline modes ---
    # opencv = zero-setup gutter/contour segmentation; magi / yolo = ML adapters
    panel_detector_mode: Literal["opencv", "magi", "yolo"] = "opencv"
    # gemini = real VLM; ocr = local PP-OCRv5 reading; mock = deterministic demo; auto = gemini if key present else ocr
    vlm_mode: Literal["auto", "gemini", "ocr", "mock"] = "auto"
    # gemini = Gemini TTS; kokoro = fast local anime-dub neural TTS; edge = Azure Neural; browser = Web Speech; auto = gemini -> kokoro -> edge
    tts_mode: Literal["auto", "gemini", "kokoro", "edge", "browser"] = "auto"

    # --- Panel detection tuning ---
    panel_min_area_ratio: float = 0.015  # min panel area as a fraction of the page (or half-page for spreads)
    panel_crop_padding: float = 0.03  # padding as a fraction of page width/height
    spread_aspect_threshold: float = 1.15  # width / height above which a page is a double spread

    # --- ML detector adapters ---
    magi_model_id: str = "ragavsachdeva/magiv2"
    magi_device: str = "auto"  # auto | cpu | cuda
    yolo_model_path: str = "models/manga_panels.onnx"
    yolo_input_size: int = 640
    yolo_conf_threshold: float = 0.35
    yolo_iou_threshold: float = 0.5
    yolo_panel_class_id: int = 0  # -1 = accept every class

    # --- VLM ---
    vlm_context_panels: int = 3
    vlm_max_retries: int = 2
    script_language: str = "English"  # lines in other languages are translated into this

    # --- Server ---
    storage_dir: Path = BACKEND_DIR / "data"
    cors_origins: str = "http://localhost:3000,http://127.0.0.1:3000"
    max_upload_mb: int = 25
    max_book_upload_mb: int = 200

    @property
    def gemini_enabled(self) -> bool:
        return bool(self.gemini_api_key.strip())

    @property
    def effective_vlm_mode(self) -> str:
        if self.vlm_mode == "auto":
            return "gemini" if self.gemini_enabled else "ocr"
        return self.vlm_mode

    @property
    def kokoro_available(self) -> bool:
        kdir = BACKEND_DIR / "models" / "kokoro"
        return (kdir / "kokoro-v1.0.int8.onnx").exists() and (kdir / "voices-v1.0.bin").exists()

    @property
    def effective_tts_mode(self) -> str:
        if self.tts_mode == "auto":
            if self.gemini_enabled:
                return "gemini"
            return "kokoro" if self.kokoro_available else "edge"
        return self.tts_mode

    @property
    def cors_origin_list(self) -> list[str]:
        return [o.strip() for o in self.cors_origins.split(",") if o.strip()]


@lru_cache
def get_settings() -> Settings:
    s = Settings()
    if not s.storage_dir.is_absolute():
        s.storage_dir = (BACKEND_DIR / s.storage_dir).resolve()
    s.storage_dir.mkdir(parents=True, exist_ok=True)
    return s
