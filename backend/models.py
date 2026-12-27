"""Pydantic schemas shared by the API and the services."""
from __future__ import annotations

from enum import Enum
from typing import Literal, Optional

from pydantic import BaseModel, Field

ReadingDirection = Literal["rtl", "ltr"]


# --------------------------------------------------------------------------- panels
class Panel(BaseModel):
    index: int = Field(description="Reading-order index (0-based)")
    bbox: list[float] = Field(description="Normalised [x1, y1, x2, y2] in 0..1")
    bbox_px: list[int] = Field(description="Pixel [x1, y1, x2, y2]")
    crop_box_px: list[int] = Field(description="Padded pixel crop box [x1, y1, x2, y2]")
    crop_bbox: list[float] = Field(description="Normalised padded crop box")
    side: Literal["single", "right", "left", "center"] = "single"
    confidence: float = 1.0
    crop_url: str = ""


# --------------------------------------------------------------------------- VLM output
class LineType(str, Enum):
    dialogue = "dialogue"
    thought = "thought"
    narration = "narration"
    sfx = "sfx"


class ScriptLine(BaseModel):
    """One spoken unit. This exact shape is enforced as Gemini's response schema."""

    speaker: str = Field(description="Consistent character name; 'Narrator' for captions, 'SFX' for sound effects")
    speaker_archetype: str = Field(description="Short vocal archetype, e.g. 'teenage boy, energetic'")
    type: LineType
    text: str = Field(description="Exact text in the bubble/caption, translated to English if needed")
    emotion: str = Field(description="Single-word emotion, e.g. panicked, smug, tender, furious")
    intensity: float = Field(description="Emotional intensity from 0.0 (flat) to 1.0 (extreme)")
    delivery: str = Field(description="Acting direction: pace, volume, breathiness, etc.")
    sfx_cue: Optional[str] = Field(default=None, description="snake_case ambient/sound cue or null")


class SfxEvent(BaseModel):
    label: str = Field(description="Original Japanese/written SFX text or visual action label (not spoken by TTS)")
    cue: str = Field(description="Sound cue id (e.g. sword_clash, explosion, heavy_impact, magic_energy, wind_whoosh, crowd_cheer)")
    source: Literal["japanese", "written", "scene"] = "written"


class PanelScript(BaseModel):
    panel_index: int
    panel_mood: str
    panel_ambience: str = Field(
        default="quiet_indoor",
        description="Subtle background environment: battle_tension, crowd_arena, wind_outdoor, rain_night, ominous_dark, emotional_calm, quiet_indoor",
    )
    sfx_events: list[SfxEvent] = Field(
        default_factory=list,
        description="Non-spoken SFX cues from Japanese/written SFX or panel action",
    )
    lines: list[ScriptLine]


# --------------------------------------------------------------------------- cast / voices
class BrowserVoice(BaseModel):
    """Prosody hints for the Web Speech API fallback."""

    gender: Literal["male", "female", "neutral"] = "neutral"
    pitch: float = 1.0  # 0..2
    rate: float = 1.0  # 0.1..10


class CastMember(BaseModel):
    name: str
    archetype: str = ""
    gender: Literal["male", "female", "neutral"] = "neutral"
    age_group: Literal["child", "teen", "adult", "elder"] = "adult"
    voice_id: str = Field(description="Gemini prebuilt voice name")
    voice_locked: bool = False  # set when the user overrides the voice manually
    browser_voice: BrowserVoice = BrowserVoice()
    first_seen_panel: int = 0
    line_count: int = 0


class Cast(BaseModel):
    series_id: str
    members: dict[str, CastMember] = {}


# --------------------------------------------------------------------------- page document
class PageDoc(BaseModel):
    page_id: str
    series_id: str
    filename: str
    width: int
    height: int
    reading_direction: ReadingDirection
    is_spread: bool
    detector: str
    image_url: str
    panels: list[Panel]
    scripts: list[PanelScript] = []
    script_status: Literal["none", "running", "done", "error"] = "none"
    vlm_mode: str = ""
    created_at: str = ""


class BookDoc(BaseModel):
    book_id: str
    series_id: str
    title: str
    filename: str
    kind: Literal["cbz", "pdf"]
    page_count: int
    reading_direction: ReadingDirection
    entries: list[str] = []  # CBZ archive image paths in natural order (empty for PDF)
    page_ids: dict[int, str] = {}  # 0-based page index -> cached page_id
    created_at: str = ""


class BookOpenResult(BaseModel):
    book: BookDoc
    page_index: int
    page: PageDoc


class VoiceOverride(BaseModel):
    voice_id: str


class LineEdit(BaseModel):
    text: Optional[str] = None
    emotion: Optional[str] = None
    intensity: Optional[float] = None
    delivery: Optional[str] = None
    speaker: Optional[str] = None
