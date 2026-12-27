"use client";

import { useEffect, useRef, useState } from "react";
import { AMBIENCE_LABELS } from "@/lib/ambience";
import { emotionStyle, LINE_TYPE_ICON } from "@/lib/emotion";
import { playSfx } from "@/lib/sfx";
import type { Cast, PageDoc, PanelScript, QueueItem, ScriptLine } from "@/lib/types";

interface Props {
  page: PageDoc;
  cast: Cast | null;
  queue: QueueItem[];
  activeQueueIndex: number;
  streaming: boolean;
  streamProgress: number;
  streamErrors: string[];
  onGenerate: () => void;
  onJumpToQueue: (idx: number) => void;
  onEditLine: (
    panelIndex: number,
    lineIndex: number,
    patch: Partial<Pick<ScriptLine, "text" | "emotion" | "intensity" | "delivery" | "speaker">>,
  ) => Promise<void>;
}

const SPEAKER_COLORS = [
  "text-rose-300",
  "text-amber-300",
  "text-sky-300",
  "text-emerald-300",
  "text-violet-300",
  "text-pink-300",
  "text-cyan-300",
];

function speakerColor(name: string) {
  if (name === "Narrator") return "text-zinc-300";
  if (name === "SFX") return "text-amber-400";
  let h = 0;
  for (let i = 0; i < name.length; i++) h = (h * 31 + name.charCodeAt(i)) | 0;
  return SPEAKER_COLORS[Math.abs(h) % SPEAKER_COLORS.length];
}

export function ScriptPanel({
  page,
  cast,
  queue,
  activeQueueIndex,
  streaming,
  streamProgress,
  streamErrors,
  onGenerate,
  onJumpToQueue,
  onEditLine,
}: Props) {
  const activeRef = useRef<HTMLDivElement>(null);
  const [editing, setEditing] = useState<string | null>(null);
  const [draft, setDraft] = useState<{
    speaker: string;
    text: string;
    emotion: string;
    intensity: number;
    delivery: string;
  } | null>(null);
  const [saving, setSaving] = useState(false);

  const activeKey = queue[activeQueueIndex]?.key ?? null;

  useEffect(() => {
    activeRef.current?.scrollIntoView({ behavior: "smooth", block: "nearest" });
  }, [activeKey]);

  const queueIndexFor = (panelIndex: number, lineIndex: number) =>
    queue.findIndex((q) => q.panelIndex === panelIndex && q.lineIndex === lineIndex);

  const exportJson = () => {
    const blob = new Blob([JSON.stringify({ page_id: page.page_id, panels: page.scripts, cast }, null, 2)], {
      type: "application/json",
    });
    const url = URL.createObjectURL(blob);
    const a = document.createElement("a");
    a.href = url;
    a.download = `${page.filename.replace(/\.[^.]+$/, "")}_script.json`;
    a.click();
    URL.revokeObjectURL(url);
  };

  const startEdit = (panelIndex: number, lineIndex: number, line: ScriptLine) => {
    setEditing(`${panelIndex}:${lineIndex}`);
    setDraft({
      speaker: line.speaker,
      text: line.text,
      emotion: line.emotion,
      intensity: line.intensity,
      delivery: line.delivery,
    });
  };

  const commitEdit = async (panelIndex: number, lineIndex: number) => {
    if (!draft) return;
    setSaving(true);
    try {
      await onEditLine(panelIndex, lineIndex, draft);
      setEditing(null);
      setDraft(null);
    } finally {
      setSaving(false);
    }
  };

  const scriptByPanel = new Map<number, PanelScript>(page.scripts.map((s) => [s.panel_index, s]));

  return (
    <div className="flex flex-col flex-1 min-h-0">
      {/* Header action bar */}
      <div className="flex items-center justify-between gap-2 px-3 py-2.5 border-b border-zinc-800/80 bg-zinc-950/60">
        <div className="text-xs text-zinc-400">
          {streaming ? (
            <span className="inline-flex items-center gap-2 text-amber-300 font-medium">
              <span className="h-2 w-2 rounded-full bg-amber-400 animate-pulse" />
              Transcribing panel {Math.min(streamProgress + 1, page.panels.length)} of {page.panels.length}...
            </span>
          ) : page.scripts.length > 0 ? (
            <span>
              {page.scripts.reduce((n, s) => n + s.lines.length, 0)} lines ·{" "}
              <span className="font-mono text-zinc-300">{page.vlm_mode || "ready"}</span>
            </span>
          ) : (
            <span>Ready to extract emotion-tagged dialogue</span>
          )}
        </div>
        <div className="flex items-center gap-1.5">
          {page.scripts.length > 0 && (
            <button
              type="button"
              onClick={exportJson}
              className="rounded-lg border border-zinc-800 bg-zinc-900 px-2.5 py-1 text-xs text-zinc-300 hover:border-zinc-600 hover:text-white transition"
            >
              Export JSON
            </button>
          )}
          <button
            type="button"
            disabled={streaming}
            onClick={onGenerate}
            className="rounded-lg bg-rose-500 hover:bg-rose-400 disabled:opacity-50 px-3 py-1 text-xs font-semibold text-white transition"
          >
            {streaming ? "Working..." : page.scripts.length > 0 ? "Regenerate" : "Extract Script"}
          </button>
        </div>
      </div>

      {/* Streaming progress bar */}
      {streaming && (
        <div className="h-1 bg-zinc-900 overflow-hidden">
          <div
            className="h-full bg-gradient-to-r from-rose-500 via-amber-400 to-violet-500 transition-all duration-300"
            style={{ width: `${Math.round((streamProgress / Math.max(1, page.panels.length)) * 100)}%` }}
          />
        </div>
      )}

      {streamErrors.length > 0 && (
        <div className="mx-3 mt-2 rounded-lg border border-amber-500/40 bg-amber-500/10 px-3 py-2 text-xs text-amber-200">
          {streamErrors.map((e, idx) => (
            <div key={idx}>{e}</div>
          ))}
        </div>
      )}

      {/* Script list */}
      <div className="flex-1 overflow-y-auto p-3 space-y-3">
        {page.scripts.length === 0 && !streaming && (
          <div className="rounded-xl border border-dashed border-zinc-800 p-6 text-center space-y-3">
            <div className="text-2xl">🎭</div>
            <p className="text-sm text-zinc-300 font-medium">No dialogue extracted yet</p>
            <p className="text-xs text-zinc-500">
              Click &ldquo;Extract Script&rdquo; to analyze each cropped panel in reading order with rolling story
              context.
            </p>
          </div>
        )}

        {page.panels.map((p) => {
          const ps = scriptByPanel.get(p.index);
          if (!ps) {
            if (!streaming) return null;
            return (
              <div
                key={p.index}
                className="rounded-xl border border-zinc-800/70 bg-zinc-950/40 p-3 flex items-center justify-between text-xs text-zinc-500"
              >
                <span className="font-mono">Panel #{p.index + 1}</span>
                <span>{p.index === streamProgress ? "Analyzing panel image..." : "Queued"}</span>
              </div>
            );
          }

          return (
            <div key={p.index} className="rounded-xl border border-zinc-800/90 bg-zinc-950/75 overflow-hidden">
              <div className="flex flex-wrap items-center justify-between gap-1.5 px-3 py-1.5 bg-zinc-900/70 border-b border-zinc-800/80 text-xs">
                <span className="font-mono font-semibold text-zinc-200">Panel #{p.index + 1}</span>
                <div className="flex items-center gap-1.5">
                  {ps.panel_ambience && AMBIENCE_LABELS[ps.panel_ambience] && (
                    <span
                      title="Adaptive background ambience for this panel"
                      className="rounded-full bg-zinc-800/80 border border-zinc-700/70 px-2 py-0.5 text-[10px] text-zinc-300"
                    >
                      {AMBIENCE_LABELS[ps.panel_ambience]}
                    </span>
                  )}
                  <span className="rounded-full bg-zinc-800 px-2 py-0.5 text-[11px] text-zinc-300">
                    {ps.panel_mood}
                  </span>
                </div>
              </div>

              {/* Clearly separated written / Japanese / scene SFX strip (played as sound, never spoken) */}
              {ps.sfx_events && ps.sfx_events.length > 0 && (
                <div className="flex flex-wrap items-center gap-1.5 px-3 py-1.5 bg-amber-500/[0.05] border-b border-zinc-800/70 text-[11px]">
                  <span className="font-mono text-[10px] uppercase tracking-wider text-amber-400/90">SFX</span>
                  {ps.sfx_events.map((ev, si) => (
                    <button
                      key={`${ev.cue}-${si}`}
                      type="button"
                      onClick={() => void playSfx(ev.cue, 0.32)}
                      title={`Preview ${ev.source} SFX (${ev.cue}) — played as sound effect, not spoken`}
                      className="inline-flex items-center gap-1 rounded-md border border-amber-500/30 bg-amber-500/10 hover:bg-amber-500/20 px-2 py-0.5 text-[10px] font-mono text-amber-200 transition"
                    >
                      <span>🔊</span>
                      <span>{ev.label}</span>
                      <span className="text-amber-400/70">· {ev.cue.replace(/_/g, " ")}</span>
                    </button>
                  ))}
                </div>
              )}

              {ps.lines.length === 0 ? (
                <div
                  ref={activeKey === `${p.index}:-1` ? activeRef : null}
                  onClick={() => {
                    const qi = queueIndexFor(p.index, -1);
                    if (qi >= 0) onJumpToQueue(qi);
                  }}
                  className={`px-3 py-2.5 text-xs italic cursor-pointer transition ${
                    activeKey === `${p.index}:-1`
                      ? "bg-rose-500/15 text-zinc-200"
                      : "text-zinc-500 hover:bg-zinc-900/50"
                  }`}
                >
                  {ps.sfx_events && ps.sfx_events.length > 0
                    ? "(Action panel — plays SFX only, no spoken dialogue)"
                    : "(Silent beat — no spoken dialogue)"}
                </div>
              ) : (
                <div className="divide-y divide-zinc-800/60">
                  {ps.lines.map((line, li) => {
                    const key = `${p.index}:${li}`;
                    const isActive = activeKey === key;
                    const isEditing = editing === key;
                    const emo = emotionStyle(line.emotion);
                    const member = cast?.members[line.speaker];

                    if (isEditing && draft) {
                      return (
                        <div key={key} className="p-3 bg-zinc-900/80 space-y-2 text-xs">
                          <div className="grid grid-cols-2 gap-2">
                            <input
                              value={draft.speaker}
                              onChange={(e) => setDraft({ ...draft, speaker: e.target.value })}
                              placeholder="Speaker"
                              className="rounded-md border border-zinc-700 bg-zinc-950 px-2 py-1 text-zinc-100"
                            />
                            <input
                              value={draft.emotion}
                              onChange={(e) => setDraft({ ...draft, emotion: e.target.value })}
                              placeholder="Emotion"
                              className="rounded-md border border-zinc-700 bg-zinc-950 px-2 py-1 text-zinc-100"
                            />
                          </div>
                          <textarea
                            rows={2}
                            value={draft.text}
                            onChange={(e) => setDraft({ ...draft, text: e.target.value })}
                            className="w-full rounded-md border border-zinc-700 bg-zinc-950 px-2 py-1.5 text-zinc-100"
                          />
                          <div className="flex items-center gap-2">
                            <span className="text-zinc-400">Intensity</span>
                            <input
                              type="range"
                              min={0}
                              max={1}
                              step={0.05}
                              value={draft.intensity}
                              onChange={(e) => setDraft({ ...draft, intensity: parseFloat(e.target.value) })}
                              className="flex-1 accent-rose-500"
                            />
                            <span className="font-mono w-9 text-right">{draft.intensity.toFixed(2)}</span>
                          </div>
                          <input
                            value={draft.delivery}
                            onChange={(e) => setDraft({ ...draft, delivery: e.target.value })}
                            placeholder="Delivery cues (pace, volume, breath...)"
                            className="w-full rounded-md border border-zinc-700 bg-zinc-950 px-2 py-1 text-zinc-100"
                          />
                          <div className="flex justify-end gap-2 pt-1">
                            <button
                              type="button"
                              onClick={() => {
                                setEditing(null);
                                setDraft(null);
                              }}
                              className="rounded-md border border-zinc-700 px-2.5 py-1 text-zinc-300 hover:bg-zinc-800"
                            >
                              Cancel
                            </button>
                            <button
                              type="button"
                              disabled={saving}
                              onClick={() => void commitEdit(p.index, li)}
                              className="rounded-md bg-rose-500 hover:bg-rose-400 px-3 py-1 font-medium text-white disabled:opacity-50"
                            >
                              {saving ? "Saving..." : "Save"}
                            </button>
                          </div>
                        </div>
                      );
                    }

                    return (
                      <div
                        key={key}
                        ref={isActive ? activeRef : null}
                        onClick={() => {
                          const qi = queueIndexFor(p.index, li);
                          if (qi >= 0) onJumpToQueue(qi);
                        }}
                        className={`group p-3 cursor-pointer transition relative ${
                          isActive ? "bg-zinc-900/95" : "hover:bg-zinc-900/50"
                        }`}
                        style={isActive ? { boxShadow: `inset 3px 0 0 ${emo.hex}` } : undefined}
                      >
                        <div className="flex items-center justify-between gap-2 text-xs">
                          <div className="flex items-center gap-1.5 min-w-0">
                            <span>{LINE_TYPE_ICON[line.type] ?? "💬"}</span>
                            <span className={`font-semibold truncate ${speakerColor(line.speaker)}`}>
                              {line.speaker}
                            </span>
                            {member && (
                              <span className="font-mono text-[10px] text-zinc-500 bg-zinc-900 border border-zinc-800 rounded px-1.5 py-0.2">
                                {member.voice_id}
                              </span>
                            )}
                          </div>
                          <div className="flex items-center gap-1.5 shrink-0">
                            <span className={`rounded-full border px-2 py-0.5 text-[10px] font-medium ${emo.chip}`}>
                              {line.emotion}
                            </span>
                            <button
                              type="button"
                              title="Edit line"
                              onClick={(e) => {
                                e.stopPropagation();
                                startEdit(p.index, li, line);
                              }}
                              className="opacity-0 group-hover:opacity-100 rounded px-1.5 py-0.5 text-[11px] text-zinc-400 hover:text-white hover:bg-zinc-800 transition"
                            >
                              ✎
                            </button>
                          </div>
                        </div>

                        <p className="mt-1.5 text-sm text-zinc-100 leading-snug">
                          {line.type === "thought" ? <em className="text-zinc-300">{line.text}</em> : line.text}
                        </p>

                        <div className="mt-2 flex flex-wrap items-center gap-2 text-[11px] text-zinc-400">
                          {/* Intensity meter */}
                          <div className="flex items-center gap-1.5" title={`Intensity ${line.intensity}`}>
                            <div className="w-12 h-1.5 rounded-full bg-zinc-800 overflow-hidden">
                              <div
                                className="h-full rounded-full"
                                style={{ width: `${Math.round(line.intensity * 100)}%`, backgroundColor: emo.hex }}
                              />
                            </div>
                            <span className="font-mono text-[10px] text-zinc-500">
                              {line.intensity.toFixed(2)}
                            </span>
                          </div>

                          {line.delivery && <span className="italic text-zinc-500 truncate">{line.delivery}</span>}

                          {line.sfx_cue && (
                            <button
                              type="button"
                              onClick={(e) => {
                                e.stopPropagation();
                                void playSfx(line.sfx_cue, 0.35);
                              }}
                              title="Click to preview SFX"
                              className="ml-auto rounded border border-zinc-800 bg-zinc-900 hover:border-amber-500/50 px-1.5 py-0.5 font-mono text-[10px] text-amber-300"
                            >
                              🔊 {line.sfx_cue}
                            </button>
                          )}
                        </div>
                      </div>
                    );
                  })}
                </div>
              )}
            </div>
          );
        })}
      </div>
    </div>
  );
}
