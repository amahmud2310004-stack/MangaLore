"use client";

import { useRef, useState } from "react";
import type { Health, ReadingDirection } from "@/lib/types";

interface Props {
  direction: ReadingDirection;
  onDirectionChange: (d: ReadingDirection) => void;
  seriesId: string;
  onSeriesChange: (s: string) => void;
  busy: boolean;
  error: string | null;
  health: Health | null;
  onUploadFile: (file: File) => void;
  onLoadSample: (kind: "single" | "spread") => void;
}

export function UploadStage({
  direction,
  onDirectionChange,
  seriesId,
  onSeriesChange,
  busy,
  error,
  health,
  onUploadFile,
  onLoadSample,
}: Props) {
  const inputRef = useRef<HTMLInputElement>(null);
  const [dragging, setDragging] = useState(false);

  const handleFiles = (files: FileList | null) => {
    const f = files?.[0];
    if (f) onUploadFile(f);
  };

  return (
    <div className="flex-1 bg-halftone flex items-center justify-center p-6 md:p-10">
      <div className="w-full max-w-3xl space-y-6">
        <div className="text-center space-y-2">
          <div className="inline-flex items-center gap-2 rounded-full border border-rose-500/30 bg-rose-500/10 px-3 py-1 text-xs font-medium text-rose-300">
            <span className="h-1.5 w-1.5 rounded-full bg-rose-400" />
            Panel Detection · Gemini 2.5 Flash Script · Character-Consistent Voice
          </div>
          <h1 className="text-3xl md:text-4xl font-bold tracking-tight text-white">
            Turn any manga page into an{" "}
            <span className="bg-gradient-to-r from-rose-400 via-amber-300 to-violet-400 bg-clip-text text-transparent">
              expressive audio drama
            </span>
          </h1>
          <p className="text-sm text-zinc-400 max-w-xl mx-auto">
            Upload a full manga page or double-page spread. Panels are segmented in reading order, transcribed with
            emotion &amp; acting tags, and read aloud with persistent per-character voices synced to the page.
          </p>
        </div>

        {/* Settings bar */}
        <div className="flex flex-wrap items-center justify-between gap-3 rounded-xl border border-zinc-800 bg-zinc-950/80 px-4 py-3">
          <div className="flex items-center gap-2">
            <span className="text-xs font-medium uppercase tracking-wider text-zinc-400">Reading Order</span>
            <div className="inline-flex rounded-lg bg-zinc-900 p-0.5 border border-zinc-800">
              <button
                type="button"
                onClick={() => onDirectionChange("rtl")}
                className={`px-3 py-1 text-xs font-medium rounded-md transition ${
                  direction === "rtl"
                    ? "bg-rose-500 text-white shadow-sm"
                    : "text-zinc-400 hover:text-zinc-200"
                }`}
              >
                ◀ RTL (Manga)
              </button>
              <button
                type="button"
                onClick={() => onDirectionChange("ltr")}
                className={`px-3 py-1 text-xs font-medium rounded-md transition ${
                  direction === "ltr"
                    ? "bg-rose-500 text-white shadow-sm"
                    : "text-zinc-400 hover:text-zinc-200"
                }`}
              >
                LTR (Comic) ▶
              </button>
            </div>
          </div>

          <label className="flex items-center gap-2 text-xs text-zinc-400">
            <span className="uppercase tracking-wider font-medium">Series Cast</span>
            <input
              type="text"
              value={seriesId}
              onChange={(e) => onSeriesChange(e.target.value.replace(/[^A-Za-z0-9_-]/g, ""))}
              placeholder="default"
              className="w-36 rounded-lg border border-zinc-800 bg-zinc-900 px-2.5 py-1 text-xs text-zinc-100 font-mono focus:border-rose-500 focus:outline-none"
            />
          </label>
        </div>

        {/* Dropzone */}
        <div
          onDragOver={(e) => {
            e.preventDefault();
            setDragging(true);
          }}
          onDragLeave={() => setDragging(false)}
          onDrop={(e) => {
            e.preventDefault();
            setDragging(false);
            handleFiles(e.dataTransfer.files);
          }}
          onClick={() => !busy && inputRef.current?.click()}
          className={`group relative cursor-pointer rounded-2xl border-2 border-dashed p-10 text-center transition ${
            dragging
              ? "border-rose-400 bg-rose-500/10"
              : "border-zinc-700/80 bg-zinc-950/75 hover:border-rose-500/60 hover:bg-zinc-900/70"
          } ${busy ? "pointer-events-none opacity-60" : ""}`}
        >
          <input
            ref={inputRef}
            type="file"
            accept="image/png,image/jpeg,image/webp,.pdf,.cbz,application/pdf,application/x-cbz,application/vnd.comicbook+zip"
            className="hidden"
            onChange={(e) => handleFiles(e.target.files)}
          />
          <div className="mx-auto mb-4 flex h-14 w-14 items-center justify-center rounded-2xl bg-zinc-900 border border-zinc-800 text-2xl group-hover:scale-105 transition">
            {busy ? "⏳" : "📖"}
          </div>
          <p className="text-base font-semibold text-zinc-100">
            {busy
              ? "Extracting pages & detecting panels in reading order..."
              : "Drop a manga page, PDF, or CBZ chapter here — or click to browse"}
          </p>
          <p className="mt-1 text-xs text-zinc-400">
            Supports PNG, JPG, WebP, multi-page PDF &amp; CBZ archives · Double-page spreads split automatically
          </p>
        </div>

        {/* Quick demo buttons */}
        <div className="flex flex-wrap items-center justify-center gap-3">
          <button
            type="button"
            disabled={busy}
            onClick={() => onLoadSample("single")}
            className="inline-flex items-center gap-2 rounded-xl border border-zinc-700 bg-zinc-900 px-4 py-2.5 text-sm font-medium text-zinc-100 hover:border-rose-500/60 hover:bg-zinc-800 transition disabled:opacity-50"
          >
            <span>✨</span> Try Sample Manga Page (6 panels)
          </button>
          <button
            type="button"
            disabled={busy}
            onClick={() => onLoadSample("spread")}
            className="inline-flex items-center gap-2 rounded-xl border border-zinc-800 bg-zinc-950 px-4 py-2.5 text-sm font-medium text-zinc-300 hover:border-violet-500/60 hover:text-white transition disabled:opacity-50"
          >
            <span>🗂️</span> Try Double-Page Spread (12 panels)
          </button>
        </div>

        {error && (
          <div className="rounded-xl border border-red-500/40 bg-red-500/10 px-4 py-3 text-sm text-red-200">
            {error}
          </div>
        )}

        {/* Pipeline strip */}
        <div className="grid grid-cols-1 md:grid-cols-3 gap-3 pt-2">
          <div className="rounded-xl border border-zinc-800/80 bg-zinc-950/60 p-3.5">
            <div className="text-xs font-mono text-rose-400">STEP A · PANELS</div>
            <div className="mt-1 text-sm font-medium text-zinc-100">
              {health ? health.panel_detector : "OpenCV / Magi v2 / YOLO"}
            </div>
            <p className="mt-1 text-xs text-zinc-400">
              Recursive XY-Cut ordering with 3%-padded crops so speech bubbles never clip.
            </p>
          </div>
          <div className="rounded-xl border border-zinc-800/80 bg-zinc-950/60 p-3.5">
            <div className="text-xs font-mono text-amber-400">STEP B · VISION SCRIPT</div>
            <div className="mt-1 text-sm font-medium text-zinc-100">
              {health?.vlm_mode === "gemini"
                ? health.vlm_model
                : health?.vlm_mode === "ocr"
                  ? "Local PP-OCRv5 (English)"
                  : "Gemini 2.5 Flash / Local OCR"}
            </div>
            <p className="mt-1 text-xs text-zinc-400">
              Sequential structured JSON with rolling 3-panel story memory &amp; emotion intensity.
            </p>
          </div>
          <div className="rounded-xl border border-zinc-800/80 bg-zinc-950/60 p-3.5">
            <div className="text-xs font-mono text-violet-400">STEP C · VOICE CAST</div>
            <div className="mt-1 text-sm font-medium text-zinc-100">
              {health?.tts_mode === "gemini"
                ? "Gemini Expressive TTS"
                : health?.tts_mode === "kokoro"
                  ? "Kokoro Anime-Dub TTS (Local)"
                  : health?.tts_mode === "edge"
                    ? "Azure Neural Voices (Free)"
                    : "Web Speech Fallback"}
            </div>
            <p className="mt-1 text-xs text-zinc-400">
              Consistent per-character voices, acting delivery cues &amp; procedural Web Audio SFX.
            </p>
          </div>
        </div>
      </div>
    </div>
  );
}
