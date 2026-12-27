"""Step B - Vision-to-Script with emotion tagging (Gemini 2.5 Flash, structured JSON).

Panels are processed sequentially in reading order. Each request carries:
  * the padded panel crop,
  * a rolling summary of the previous N panels' lines (default 3),
  * the active cast list (names + vocal traits) so speaker names stay consistent.
The response is constrained to the ``PanelScript`` JSON schema.
"""
from __future__ import annotations

import json
import logging
import time
from pathlib import Path
from typing import Iterable, Iterator, Optional, Sequence

import cv2

from config import Settings, get_settings
from models import Cast, LineType, Panel, PanelScript, ScriptLine, SfxEvent
from services.voice_casting import ensure_member, normalize_speaker

log = logging.getLogger(__name__)

SYSTEM_INSTRUCTION = """You are a manga script supervisor preparing an expressive audio-drama script.
You receive ONE cropped manga panel (it may include slight padding showing parts of neighbouring panels -
ignore any text that clearly belongs to a neighbouring panel at the crop edges).

Transcribe every meaningful spoken line that belongs to this panel as script lines, in correct reading order
({order_hint}). Skip irrelevant metadata such as author/translator/lettering credits, publisher logos,
isolated punctuation-only bubbles (like "?!"), and repetitive background sound-effect lettering ("KREE", "DAK",
"CLONK") — put ambient/impact sound cues in `sfx_cue` instead of cluttering spoken dialogue.

For every line decide:
- type: "dialogue" (speech bubble), "thought" (cloud / borderless inner monologue), "narration"
  (rectangular caption box), or "sfx" (only if a prominent story-critical sound effect).
- speaker: a consistent character name. Use the EXACT name from the active cast list when the speaker
  is already known. If a panel only has ONE speaker across multiple connected or adjacent speech bubbles,
  assign the EXACT SAME speaker to every bubble they say. If the real name is unknown, invent a short
  stable descriptive label (e.g. "Ponytail Girl", "Scarred Man") and keep reusing it. Use "Narrator" for captions.
- speaker_archetype: brief vocal casting note that ALWAYS explicitly includes the character's visual gender
  and age from the panel artwork + personality (e.g. "teenage boy, energetic", "young woman, fierce",
  "adult man, stern").
- text: the exact words, translated into natural {language} if they are in another language.
- emotion: ONE lowercase word (e.g. panicked, smug, tender, furious, deadpan, teasing, terrified, joyful).
- intensity: 0.0 (flat) to 1.0 (screaming / sobbing). Use bubble shape, font size, bold/jagged borders,
  sweat drops, speed lines and facial expression as evidence.
- delivery: concise acting direction for a voice actor (pace, volume, breath, pitch, pauses).
- sfx_cue: optional snake_case sound effect cue for this line (choose from: "sword_clash", "explosion",
  "heavy_impact", "magic_energy", "wind_whoosh", "crowd_cheer", "menacing_rumble", "heartbeat",
  "heavy_footsteps", "door_creak", "shatter", "rain", "bell", "gasp") or null.
panel_mood: one or two words describing the panel atmosphere.
panel_ambience: choose ONE subtle background soundscape for the panel environment from:
  "battle_tension", "crowd_arena", "wind_outdoor", "rain_night", "ominous_dark", "emotional_calm", "quiet_indoor".
sfx_events: list of non-spoken SFX cues drawn in the panel artwork (BOTH Japanese Katakana/Hiragana SFX
  like "ドゴォン", "ガッ", "ゴゴゴ", "ギィ", "ワァァ" AND written English SFX like "KREE", "BLAM", "DAK", "CLONK",
  plus situation-appropriate action SFX for silent fight/explosion/crowd panels). Each entry has
  {"label": original SFX text or short action label, "cue": one of the cue ids above,
   "source": "japanese" | "written" | "scene"}. Never put written or Japanese SFX into `lines`.
If the panel has no spoken dialogue/narration, return an empty "lines" list, but still fill panel_mood,
panel_ambience, and any applicable sfx_events.
Never invent dialogue that is not written in the panel."""


def _order_hint(direction: str) -> str:
    return ("Japanese manga order: right-to-left, top-to-bottom" if direction == "rtl"
            else "Western comic order: left-to-right, top-to-bottom")


def format_context(prev: list[PanelScript]) -> str:
    if not prev:
        return "(this is the first panel of the page)"
    rows = []
    for ps in prev:
        rows.append(f"Panel {ps.panel_index} [mood: {ps.panel_mood}]")
        if not ps.lines:
            rows.append("  (no text)")
        for ln in ps.lines:
            rows.append(f'  {ln.speaker} ({ln.type.value}, {ln.emotion}): "{ln.text}"')
    return "\n".join(rows)


def format_cast(cast: Cast) -> str:
    if not cast.members:
        return "(no characters identified yet)"
    return "\n".join(
        f"- {m.name}: {m.archetype or 'unknown traits'}"
        for m in cast.members.values()
        if m.name not in ("Narrator", "SFX")
    ) or "(no characters identified yet)"


def postprocess(raw: PanelScript, panel_index: int, cast: Cast) -> tuple[PanelScript, list[str]]:
    """Clamp values, normalise speakers against the cast, cast voices for new characters."""
    new_members: list[str] = []
    lines: list[ScriptLine] = []
    for ln in raw.lines:
        text = (ln.text or "").strip()
        if not text:
            continue
        speaker = normalize_speaker(ln.speaker, ln.type)
        member, created = ensure_member(cast, speaker, (ln.speaker_archetype or "").strip(), panel_index)
        member.line_count += 1
        if created:
            new_members.append(member.name)
        lines.append(
            ScriptLine(
                speaker=member.name,
                speaker_archetype=(ln.speaker_archetype or member.archetype or "").strip(),
                type=ln.type,
                text=text,
                emotion=((ln.emotion or "").strip().lower().split() or ["neutral"])[0],
                intensity=round(min(1.0, max(0.0, float(ln.intensity or 0.0))), 2),
                delivery=(ln.delivery or "").strip(),
                sfx_cue=(ln.sfx_cue or None) if ln.sfx_cue not in ("", "null", "none") else None,
            )
        )
    return (
        PanelScript(
            panel_index=panel_index,
            panel_mood=(raw.panel_mood or "neutral").strip(),
            panel_ambience=(raw.panel_ambience or "quiet_indoor").strip(),
            sfx_events=list(raw.sfx_events or []),
            lines=lines,
        ),
        new_members,
    )


# =============================================================================
class ScriptGenerator:
    def __init__(self, settings: Optional[Settings] = None):
        self.s = settings or get_settings()
        self.mode = self.s.effective_vlm_mode
        self._client = None
        if self.mode == "gemini":
            if not self.s.gemini_enabled:
                raise RuntimeError("VLM_MODE=gemini but GEMINI_API_KEY is not set")
            from google import genai

            self._client = genai.Client(api_key=self.s.gemini_api_key)

    # ------------------------------------------------------------------ gemini
    def _call_gemini(self, image_bytes: bytes, panel_index: int, direction: str,
                     context: str, cast_txt: str, total: int) -> PanelScript:
        from google.genai import types

        prompt = (
            f"Panel {panel_index + 1} of {total} on this page (panel_index = {panel_index}).\n\n"
            f"ACTIVE CAST (reuse these exact names):\n{cast_txt}\n\n"
            f"STORY SO FAR (previous panels):\n{context}\n\n"
            "Return the JSON script for THIS panel only."
        )
        config = types.GenerateContentConfig(
            system_instruction=SYSTEM_INSTRUCTION.format(order_hint=_order_hint(direction),
                                                         language=self.s.script_language),
            response_mime_type="application/json",
            response_schema=PanelScript,
            temperature=0.4,
        )
        last_err: Optional[Exception] = None
        for attempt in range(self.s.vlm_max_retries + 1):
            try:
                resp = self._client.models.generate_content(  # type: ignore[union-attr]
                    model=self.s.gemini_model,
                    contents=[types.Part.from_bytes(data=image_bytes, mime_type="image/jpeg"), prompt],
                    config=config,
                )
                parsed = getattr(resp, "parsed", None)
                if isinstance(parsed, PanelScript):
                    return parsed
                return PanelScript.model_validate(json.loads(resp.text or "{}"))
            except Exception as e:  # network / quota / schema errors -> retry with backoff
                last_err = e
                log.warning("Gemini panel %d attempt %d failed: %s", panel_index, attempt + 1, e)
                time.sleep(1.5 * (attempt + 1))
        raise RuntimeError(f"Gemini failed for panel {panel_index}: {last_err}")

    # ------------------------------------------------------------------ mock
    _MOCK_PANELS = [
        (
            "ominous",
            [
                ("Narrator", "calm adult narrator", LineType.narration,
                 "The old storeroom had been locked for ten years.", "ominous", 0.45,
                 "slow, low, measured", "heavy_footsteps"),
            ],
        ),
        (
            "tense",
            [
                ("Kenji", "teenage boy, energetic", LineType.dialogue,
                 "Wait—don't open that door!", "panicked", 0.88,
                 "fast, breathless, raising voice", "heavy_footsteps"),
            ],
        ),
        (
            "defiant",
            [
                ("Aiko", "teenage girl, stubborn and brave", LineType.dialogue,
                 "Too late! I heard something moving inside.", "defiant", 0.65,
                 "firm, slightly hushed, determined", "heartbeat"),
            ],
        ),
        (
            "eerie",
            [
                ("SFX", "sound effect", LineType.sfx,
                 "Creeeak... (heavy wooden door opening)", "eerie", 0.55,
                 "drawn-out, hollow", "door_creak"),
            ],
        ),
        (
            "exasperated",
            [
                ("Kenji", "teenage boy, energetic", LineType.thought,
                 "Why does she never listen to me...?", "exasperated", 0.48,
                 "muttered under breath, sighing", None),
            ],
        ),
        (
            "menacing",
            [
                ("Mr. Sato", "old man, gruff caretaker", LineType.dialogue,
                 "You kids shouldn't be in here.", "stern", 0.78,
                 "gravelly, slow, menacing pause before 'here'", "impact"),
            ],
        ),
    ]

    def _mock(self, panel_index: int) -> PanelScript:
        mood, entries = self._MOCK_PANELS[panel_index % len(self._MOCK_PANELS)]
        lines = [
            ScriptLine(speaker=x[0], speaker_archetype=x[1], type=x[2], text=x[3], emotion=x[4],
                       intensity=x[5], delivery=x[6], sfx_cue=x[7])
            for x in entries
        ]
        time.sleep(0.2)  # make streaming visible in the UI
        return PanelScript(panel_index=panel_index, panel_mood=mood, lines=lines)

    # ------------------------------------------------------------------ public
    def generate_panel(self, image_path: Path, panel_index: int, direction: str,
                       previous: list[PanelScript], cast: Cast, total: int) -> tuple[PanelScript, list[str]]:
        if self.mode == "mock":
            raw = self._mock(panel_index)
        elif self.mode == "ocr":
            from services.local_ocr import ocr_panel_to_script

            img = cv2.imread(str(image_path))
            raw = ocr_panel_to_script(img, panel_index, direction) if img is not None else PanelScript(
                panel_index=panel_index, panel_mood="unknown", lines=[]
            )
        else:
            raw = self._call_gemini(
                image_path.read_bytes(), panel_index, direction,
                format_context(previous[-self.s.vlm_context_panels:]), format_cast(cast), total,
            )
        return postprocess(raw, panel_index, cast)

    def iter_page(
        self,
        panel_paths: Iterable[Path],
        direction: str,
        cast: Cast,
        page_image_path: Optional[Path] = None,
        panels: Optional[Sequence[Panel]] = None,
    ) -> Iterator[tuple[PanelScript, list[str], Optional[str]]]:
        """Yield ``(panel_script, new_cast_names, error)`` sequentially in reading order."""
        paths = list(panel_paths)

        # In local OCR mode, stream panels incrementally as OCR + parallel page vision complete
        if self.mode == "ocr" and page_image_path is not None and panels is not None and page_image_path.exists():
            try:
                from services.local_ocr import iter_ocr_page_to_scripts

                page_bgr = cv2.imread(str(page_image_path))
                if page_bgr is not None:
                    for i, raw in enumerate(iter_ocr_page_to_scripts(page_bgr, panels, direction)):
                        ps, new = postprocess(raw, i, cast)
                        yield ps, new, None
                    return
            except Exception as e:
                log.exception("Whole-page local OCR failed; falling back to per-panel OCR")
                yield PanelScript(panel_index=0, panel_mood="unknown", lines=[]), [], str(e)
                return

        done: list[PanelScript] = []
        for i, p in enumerate(paths):
            try:
                ps, new = self.generate_panel(p, i, direction, done, cast, len(paths))
                err = None
            except Exception as e:
                log.exception("Script generation failed for panel %d", i)
                ps, new, err = PanelScript(panel_index=i, panel_mood="unknown", lines=[]), [], str(e)
            done.append(ps)
            yield ps, new, err
