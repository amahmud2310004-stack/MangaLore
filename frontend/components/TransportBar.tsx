"use client";

import { AMBIENCE_LABELS } from "@/lib/ambience";
import type { QueueItem } from "@/lib/types";
import type { TtsEngine } from "@/lib/usePlayer";

interface Props {
  queue: QueueItem[];
  current: number;
  playing: boolean;
  speed: number;
  sfxEnabled: boolean;
  ambienceEnabled: boolean;
  ambienceVolume: number;
  ttsMode: TtsEngine;
  serverTtsEngine: "gemini" | "kokoro" | "edge" | null;
  panelCount: number;
  notice: string | null;
  onPlay: () => void;
  onPause: () => void;
  onPrevPanel: () => void;
  onNextPanel: () => void;
  onPrevLine: () => void;
  onNextLine: () => void;
  onSpeedChange: (s: number) => void;
  onToggleSfx: () => void;
  onToggleAmbience: () => void;
  onAmbienceVolumeChange: (v: number) => void;
  onToggleTtsMode: () => void;
  onDismissNotice: () => void;
}

const SPEEDS = [0.8, 1, 1.2, 1.5];

export function TransportBar({
  queue,
  current,
  playing,
  speed,
  sfxEnabled,
  ambienceEnabled,
  ambienceVolume,
  ttsMode,
  serverTtsEngine,
  panelCount,
  notice,
  onPlay,
  onPause,
  onPrevPanel,
  onNextPanel,
  onPrevLine,
  onNextLine,
  onSpeedChange,
  onToggleSfx,
  onToggleAmbience,
  onAmbienceVolumeChange,
  onToggleTtsMode,
  onDismissNotice,
}: Props) {
  const item = queue[current];
  const disabled = queue.length === 0;

  return (
    <footer className="border-t border-zinc-800 bg-zinc-950/95 backdrop-blur px-4 py-2.5">
      {notice && (
        <div className="mb-2 flex items-center justify-between rounded-lg border border-amber-500/30 bg-amber-500/10 px-3 py-1.5 text-xs text-amber-200">
          <span>{notice}</span>
          <button type="button" onClick={onDismissNotice} className="ml-3 text-amber-300 hover:text-white">
            ✕
          </button>
        </div>
      )}

      <div className="flex flex-wrap items-center justify-between gap-3">
        {/* Transport controls */}
        <div className="flex items-center gap-1.5">
          <IconBtn onClick={onPrevPanel} disabled={disabled} title="Previous panel (Shift+←)">
            ⏮
          </IconBtn>
          <IconBtn onClick={onPrevLine} disabled={disabled || current <= 0} title="Previous line (←)">
            ‹
          </IconBtn>
          <button
            type="button"
            disabled={disabled}
            onClick={playing ? onPause : onPlay}
            title="Play / Pause (Space)"
            className="inline-flex items-center justify-center gap-1.5 rounded-full bg-rose-500 hover:bg-rose-400 disabled:bg-zinc-800 disabled:text-zinc-500 text-white font-semibold text-xs px-5 h-9 shadow-lg shadow-rose-500/20 transition"
          >
            <span>{playing ? "❚❚" : "▶"}</span>
            <span>{playing ? "Pause" : "Read Aloud"}</span>
          </button>
          <IconBtn
            onClick={onNextLine}
            disabled={disabled || current >= queue.length - 1}
            title="Next line (→)"
          >
            ›
          </IconBtn>
          <IconBtn onClick={onNextPanel} disabled={disabled} title="Next panel (Shift+→)">
            ⏭
          </IconBtn>
        </div>

        {/* Position summary */}
        <div className="flex items-center gap-3 text-xs text-zinc-400 min-w-0">
          {item ? (
            <>
              <span className="font-mono text-zinc-200 shrink-0">
                Panel {item.panelIndex + 1}/{panelCount} · Line {current + 1}/{queue.length}
              </span>
              {item.line && (
                <span className="hidden lg:inline truncate max-w-sm text-zinc-500">
                  {item.line.speaker}: &ldquo;{item.line.text}&rdquo;
                </span>
              )}
            </>
          ) : (
            <span>Extract the script to enable voice playback</span>
          )}
        </div>

        {/* Audio toggles */}
        <div className="flex items-center gap-2 text-xs">
          <div className="inline-flex rounded-lg border border-zinc-800 bg-zinc-900 p-0.5">
            {SPEEDS.map((s) => (
              <button
                key={s}
                type="button"
                onClick={() => onSpeedChange(s)}
                className={`px-2 py-1 rounded-md font-mono text-[11px] transition ${
                  speed === s ? "bg-zinc-700 text-white" : "text-zinc-400 hover:text-zinc-200"
                }`}
              >
                {s}x
              </button>
            ))}
          </div>

          <button
            type="button"
            onClick={onToggleSfx}
            title="Toggle Japanese/written/action sound effects"
            className={`rounded-lg border px-2.5 py-1.5 text-xs font-medium transition ${
              sfxEnabled
                ? "border-amber-500/40 bg-amber-500/15 text-amber-200"
                : "border-zinc-800 bg-zinc-900 text-zinc-400"
            }`}
          >
            {sfxEnabled ? "🔊 SFX" : "🔇 SFX"}
          </button>

          <div
            className={`inline-flex items-center gap-1.5 rounded-lg border px-2 py-1 text-xs transition ${
              ambienceEnabled
                ? "border-emerald-500/35 bg-emerald-500/10 text-emerald-200"
                : "border-zinc-800 bg-zinc-900 text-zinc-400"
            }`}
            title={
              item?.ambience && AMBIENCE_LABELS[item.ambience]
                ? `Subtle scene ambience (${AMBIENCE_LABELS[item.ambience]}) — auto-ducks during speech`
                : "Subtle scene background ambience (auto-ducks during speech)"
            }
          >
            <button type="button" onClick={onToggleAmbience} className="font-medium">
              {ambienceEnabled ? "🎵 BG" : "🔇 BG"}
            </button>
            {ambienceEnabled && (
              <input
                type="range"
                min={0.05}
                max={0.6}
                step={0.05}
                value={ambienceVolume}
                onChange={(e) => onAmbienceVolumeChange(parseFloat(e.target.value))}
                aria-label="Background ambience volume"
                className="w-14 accent-emerald-400 cursor-pointer"
              />
            )}
          </div>

          <button
            type="button"
            disabled={!serverTtsEngine}
            onClick={onToggleTtsMode}
            title={
              serverTtsEngine
                ? "Switch between realistic Neural TTS and Browser Web Speech"
                : "Backend server TTS disabled"
            }
            className={`rounded-lg border px-2.5 py-1.5 text-xs font-medium transition disabled:cursor-default ${
              ttsMode !== "browser"
                ? "border-violet-500/40 bg-violet-500/15 text-violet-200"
                : "border-zinc-800 bg-zinc-900 text-zinc-300"
            }`}
          >
            {ttsMode === "gemini"
              ? "✦ Gemini TTS"
              : ttsMode === "kokoro"
                ? "🎌 Anime Dub"
                : ttsMode === "edge"
                  ? "🎙 Neural Voice"
                  : "🗣 Browser Voice"}
          </button>
        </div>
      </div>
    </footer>
  );
}

function IconBtn({
  children,
  onClick,
  disabled,
  title,
}: {
  children: React.ReactNode;
  onClick: () => void;
  disabled?: boolean;
  title: string;
}) {
  return (
    <button
      type="button"
      onClick={onClick}
      disabled={disabled}
      title={title}
      className="h-9 w-9 rounded-lg border border-zinc-800 bg-zinc-900 hover:border-zinc-600 hover:text-white text-zinc-300 disabled:opacity-40 flex items-center justify-center text-sm transition"
    >
      {children}
    </button>
  );
}
