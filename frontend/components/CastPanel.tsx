"use client";

import { useState } from "react";
import { voicePreviewUrl } from "@/lib/api";
import { pickBrowserVoice, speakBrowser } from "@/lib/speech";
import type { Cast, CastMember, VoiceInfo } from "@/lib/types";
import type { TtsEngine } from "@/lib/usePlayer";

interface Props {
  cast: Cast | null;
  voices: VoiceInfo[];
  ttsMode: TtsEngine;
  onChangeVoice: (name: string, voiceId: string) => Promise<void>;
  onResetCast: () => Promise<void>;
}

export function CastPanel({ cast, voices, ttsMode, onChangeVoice, onResetCast }: Props) {
  const members: CastMember[] = cast ? Object.values(cast.members) : [];
  const [testing, setTesting] = useState<string | null>(null);

  const preview = async (m: CastMember) => {
    if (ttsMode !== "browser") {
      setTesting(m.name);
      try {
        const audio = new Audio(voicePreviewUrl(m.voice_id));
        audio.onended = () => setTesting(null);
        audio.onerror = () => setTesting(null);
        await audio.play();
        return;
      } catch {
        setTesting(null);
      }
    }
    const voice = pickBrowserVoice(m.name, m.browser_voice.gender);
    speakBrowser(
      `Wait! Hold on, we can't give up just yet!`,
      { pitch: m.browser_voice.pitch, rate: m.browser_voice.rate, volume: 1, voice },
      1,
    );
  };

  return (
    <div className="flex flex-col flex-1 min-h-0">
      <div className="flex items-center justify-between px-3 py-2.5 border-b border-zinc-800/80 bg-zinc-950/60 text-xs">
        <span className="text-zinc-400">
          Series cast: <span className="font-mono text-zinc-200">{cast?.series_id || "default"}</span> (
          {members.length})
        </span>
        {members.length > 0 && (
          <button
            type="button"
            onClick={() => void onResetCast()}
            className="rounded-lg border border-zinc-800 bg-zinc-900 px-2.5 py-1 text-zinc-400 hover:text-red-300 hover:border-red-500/40 transition"
          >
            Reset Cast
          </button>
        )}
      </div>

      <div className="flex-1 overflow-y-auto p-3 space-y-2.5">
        {members.length === 0 ? (
          <div className="rounded-xl border border-dashed border-zinc-800 p-6 text-center space-y-2">
            <div className="text-2xl">🎙️</div>
            <p className="text-sm text-zinc-300 font-medium">No characters cast yet</p>
            <p className="text-xs text-zinc-500">
              Characters are automatically cast as panels are transcribed and keep the same voice across pages in this
              series.
            </p>
          </div>
        ) : (
          members.map((m) => (
            <div
              key={m.name}
              className="rounded-xl border border-zinc-800/90 bg-zinc-950/75 p-3 space-y-2.5"
            >
              <div className="flex items-start justify-between gap-2">
                <div className="min-w-0">
                  <div className="flex items-center gap-2">
                    <span className="font-semibold text-sm text-zinc-100 truncate">{m.name}</span>
                    <span className="rounded-md bg-zinc-900 border border-zinc-800 px-1.5 py-0.5 text-[10px] font-mono text-zinc-400">
                      {m.gender} · {m.age_group}
                    </span>
                  </div>
                  {m.archetype && <p className="mt-0.5 text-xs text-zinc-400">{m.archetype}</p>}
                </div>
                <span className="shrink-0 text-[11px] font-mono text-zinc-500">{m.line_count} lines</span>
              </div>

              <div className="flex items-center gap-2">
                <select
                  value={m.voice_id}
                  onChange={(e) => void onChangeVoice(m.name, e.target.value)}
                  className="flex-1 rounded-lg border border-zinc-800 bg-zinc-900 px-2.5 py-1.5 text-xs text-zinc-100 focus:border-rose-500 focus:outline-none"
                >
                  {voices.map((v) => (
                    <option key={v.id} value={v.id}>
                      {v.id} ({v.gender}) — {v.tags.slice(0, 3).join(", ")}
                    </option>
                  ))}
                  {!voices.some((v) => v.id === m.voice_id) && <option value={m.voice_id}>{m.voice_id}</option>}
                </select>
                <button
                  type="button"
                  disabled={testing === m.name}
                  onClick={() => void preview(m)}
                  title="Preview voice"
                  className="rounded-lg border border-zinc-800 bg-zinc-900 hover:border-zinc-600 px-2.5 py-1.5 text-xs text-zinc-300 hover:text-white disabled:opacity-50 transition"
                >
                  {testing === m.name ? "..." : "▶ Test"}
                </button>
              </div>
            </div>
          ))
        )}
      </div>
    </div>
  );
}
