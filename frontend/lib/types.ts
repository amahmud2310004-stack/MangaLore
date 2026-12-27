export type ReadingDirection = "rtl" | "ltr";
export type LineType = "dialogue" | "thought" | "narration" | "sfx";

export interface Panel {
  index: number;
  bbox: [number, number, number, number];
  bbox_px: [number, number, number, number];
  crop_box_px: [number, number, number, number];
  crop_bbox: [number, number, number, number];
  side: "single" | "right" | "left" | "center";
  confidence: number;
  crop_url: string;
}

export interface ScriptLine {
  speaker: string;
  speaker_archetype: string;
  type: LineType;
  text: string;
  emotion: string;
  intensity: number;
  delivery: string;
  sfx_cue: string | null;
}

export interface SfxEvent {
  label: string;
  cue: string;
  source: "japanese" | "written" | "scene";
}

export interface PanelScript {
  panel_index: number;
  panel_mood: string;
  panel_ambience?: string;
  sfx_events?: SfxEvent[];
  lines: ScriptLine[];
}

export interface BrowserVoice {
  gender: "male" | "female" | "neutral";
  pitch: number;
  rate: number;
}

export interface CastMember {
  name: string;
  archetype: string;
  gender: "male" | "female" | "neutral";
  age_group: "child" | "teen" | "adult" | "elder";
  voice_id: string;
  voice_locked: boolean;
  browser_voice: BrowserVoice;
  first_seen_panel: number;
  line_count: number;
}

export interface Cast {
  series_id: string;
  members: Record<string, CastMember>;
}

export interface PageDoc {
  page_id: string;
  series_id: string;
  filename: string;
  width: number;
  height: number;
  reading_direction: ReadingDirection;
  is_spread: boolean;
  detector: string;
  image_url: string;
  panels: Panel[];
  scripts: PanelScript[];
  script_status: "none" | "running" | "done" | "error";
  vlm_mode: string;
  created_at: string;
}

export interface BookDoc {
  book_id: string;
  series_id: string;
  title: string;
  filename: string;
  kind: "cbz" | "pdf";
  page_count: number;
  reading_direction: ReadingDirection;
  entries: string[];
  page_ids: Record<string, string>;
  created_at: string;
}

export interface BookOpenResult {
  book: BookDoc;
  page_index: number;
  page: PageDoc;
}

export interface Health {
  status: string;
  panel_detector: string;
  panel_detector_requested: string;
  panel_detector_error: string | null;
  vlm_mode: "gemini" | "ocr" | "mock";
  vlm_model: string;
  tts_mode: "gemini" | "kokoro" | "edge" | "browser";
  tts_model: string;
}

export interface VoiceInfo {
  id: string;
  gender: string;
  tags: string[];
}

/** One playable unit in reading order. Panels without text get a silent "dwell" item. */
export interface QueueItem {
  key: string;
  panelIndex: number;
  lineIndex: number; // -1 = silent panel (may still carry visual/written SFX)
  line: ScriptLine | null;
  mood: string;
  ambience: string;
  sfxEvents: SfxEvent[];
}
