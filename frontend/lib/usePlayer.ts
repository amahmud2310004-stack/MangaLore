"use client";

import { useCallback, useEffect, useRef, useState } from "react";
import { ambienceEngine } from "./ambience";
import { audioUrl } from "./api";
import { browserProsody } from "./emotion";
import { playSfx } from "./sfx";
import {
  fetchDecodedClip,
  pickBrowserVoice,
  playDecodedClip,
  sleep,
  speakBrowser,
  type DecodedClip,
  type SpeakHandle,
} from "./speech";
import type { Cast, CastMember, QueueItem, ScriptLine } from "./types";

export type TtsEngine = "gemini" | "kokoro" | "edge" | "browser";

interface Options {
  queue: QueueItem[];
  pageId: string | null;
  cast: Cast | null;
  ttsMode: TtsEngine;
  streaming: boolean;
  sfxEnabled: boolean;
  ambienceEnabled: boolean;
  ambienceVolume: number;
  onFinished?: () => void;
}

const FALLBACK_MEMBER = (line: ScriptLine): CastMember => ({
  name: line.speaker,
  archetype: line.speaker_archetype,
  gender: "neutral",
  age_group: "adult",
  voice_id: "Kore",
  voice_locked: false,
  browser_voice: { gender: "neutral", pitch: 1, rate: 1 },
  first_seen_panel: 0,
  line_count: 0,
});

function findMember(cast: Cast | null, line: ScriptLine): CastMember {
  const members = cast?.members ?? {};
  return (
    members[line.speaker] ??
    Object.values(members).find((m) => m.name.toLowerCase() === line.speaker.toLowerCase()) ??
    FALLBACK_MEMBER(line)
  );
}

const isSpeakable = (item: QueueItem | undefined): boolean =>
  Boolean(item?.line && item.line.type !== "sfx" && /[A-Za-z0-9]/.test(item.line.text));

/**
 * Ultra-responsive sequential playback engine:
 * - Decodes & trims leading/trailing silence from prefetched neural TTS clips in RAM
 *   (cuts ~500ms of dead air off every speaker/panel shift!).
 * - Plays situation-wise Japanese/written/scene SFX on both silent action panels and dialogue.
 * - Crossfades non-distracting adaptive background ambience with automatic voice ducking.
 */
export function usePlayer({
  queue,
  pageId,
  cast,
  ttsMode,
  streaming,
  sfxEnabled,
  ambienceEnabled,
  ambienceVolume,
  onFinished,
}: Options) {
  const [current, setCurrent] = useState(0);
  const [playing, setPlaying] = useState(false);
  const [progress, setProgress] = useState(0);
  const [speed, setSpeed] = useState(1);
  const [notice, setNotice] = useState<string | null>(null);

  const queueRef = useRef(queue);
  const castRef = useRef(cast);
  const streamingRef = useRef(streaming);
  const speedRef = useRef(speed);
  const sfxRef = useRef(sfxEnabled);
  const ambienceRef = useRef(ambienceEnabled);
  const ttsRef = useRef(ttsMode);
  const pageRef = useRef(pageId);
  const finishedRef = useRef(onFinished);
  const tokenRef = useRef(0);
  const handleRef = useRef<SpeakHandle | null>(null);
  const serverFailures = useRef(0);
  const clipCacheRef = useRef<Map<string, Promise<DecodedClip>>>(new Map());

  useEffect(() => {
    queueRef.current = queue;
    castRef.current = cast;
    streamingRef.current = streaming;
    speedRef.current = speed;
    sfxRef.current = sfxEnabled;
    ambienceRef.current = ambienceEnabled;
    ttsRef.current = ttsMode;
    pageRef.current = pageId;
    finishedRef.current = onFinished;
  });

  useEffect(() => {
    ambienceEngine.setConfig(ambienceEnabled, ambienceVolume);
  }, [ambienceEnabled, ambienceVolume]);

  useEffect(() => {
    const cache = clipCacheRef.current;
    return () => {
      cache.clear();
    };
  }, [pageId]);

  const memberFor = useCallback((line: ScriptLine) => findMember(castRef.current, line), []);

  const urlFor = useCallback(
    (item: QueueItem) => {
      if (!item.line || !pageRef.current) return null;
      return audioUrl(pageRef.current, item.panelIndex, item.lineIndex, item.line, memberFor(item.line).voice_id);
    },
    [memberFor],
  );

  const getClip = useCallback((remoteUrl: string): Promise<DecodedClip> => {
    const cache = clipCacheRef.current;
    const existing = cache.get(remoteUrl);
    if (existing) return existing;
    const p = fetchDecodedClip(remoteUrl).catch((err) => {
      cache.delete(remoteUrl);
      throw err;
    });
    cache.set(remoteUrl, p);
    return p;
  }, []);

  const prefetch = useCallback(
    (from: number, count = 6) => {
      if (ttsRef.current === "browser" || serverFailures.current >= 3) return;
      let queued = 0;
      for (const it of queueRef.current.slice(from)) {
        if (!isSpeakable(it)) continue;
        const u = urlFor(it);
        if (u) {
          getClip(u).catch(() => {});
          queued++;
          if (queued >= count) break;
        }
      }
    },
    [urlFor, getClip],
  );

  // Pre-warm and silence-trim the first 6 spoken lines as soon as a page's script streams in
  useEffect(() => {
    if (!pageId || queue.length === 0 || ttsMode === "browser") return;
    serverFailures.current = 0;
    let count = 0;
    for (const it of queue) {
      if (!isSpeakable(it)) continue;
      const u = audioUrl(pageId, it.panelIndex, it.lineIndex, it.line!, findMember(cast, it.line!).voice_id);
      getClip(u).catch(() => {});
      count++;
      if (count >= 6) break;
    }
  }, [pageId, queue, cast, ttsMode, getClip]);

  const speakLine = useCallback(
    async (item: QueueItem, token: number) => {
      const line = item.line!;
      const member = memberFor(line);
      const onProgress = (f: number) => tokenRef.current === token && setProgress(f);
      const sp = speedRef.current;

      ambienceEngine.setSpeaking(true);
      try {
        if (ttsRef.current !== "browser" && serverFailures.current < 3) {
          try {
            const clip = await getClip(urlFor(item)!);
            if (tokenRef.current !== token) return;
            const h = playDecodedClip(clip, sp, onProgress);
            handleRef.current = h;
            await h.done;
            serverFailures.current = 0;
            return;
          } catch {
            serverFailures.current += 1;
            if (tokenRef.current !== token) return;
            setNotice(
              serverFailures.current >= 3
                ? "Neural TTS unavailable (offline?) — switched to browser voices."
                : "Neural TTS failed for this line — using browser voice.",
            );
          }
        }
        const prosody = browserProsody(member.browser_voice, line);
        const voice = pickBrowserVoice(member.name, member.browser_voice.gender);
        const h = speakBrowser(line.text, { ...prosody, voice }, sp, onProgress);
        handleRef.current = h;
        await h.done;
      } finally {
        ambienceEngine.setSpeaking(false);
      }
    },
    [urlFor, getClip, memberFor],
  );

  const run = useCallback(
    async (start: number) => {
      const token = ++tokenRef.current;
      handleRef.current?.cancel();
      setPlaying(true);
      let i = start;
      let lastSfxPanel = -1;

      while (tokenRef.current === token) {
        const q = queueRef.current;
        if (i >= q.length) {
          if (streamingRef.current) {
            await sleep(150);
            continue;
          }
          break;
        }
        const item = q[i];
        setCurrent(i);
        setProgress(0);
        prefetch(i + 1, 6);

        // Update smooth non-distracting background ambience for this panel's environment
        if (ambienceRef.current) {
          ambienceEngine.setScene(item.ambience);
        }

        // Trigger situation-wise Japanese/written/scene SFX once on panel entry
        const isPanelEntry = item.panelIndex !== lastSfxPanel;
        const panelCue = isPanelEntry && sfxRef.current ? item.sfxEvents[0]?.cue ?? item.line?.sfx_cue ?? null : null;
        if (isPanelEntry) lastSfxPanel = item.panelIndex;

        if (!item.line) {
          // Silent action panel: play its situational SFX (e.g. sword_clash / explosion / crowd_cheer) cleanly!
          if (panelCue) {
            await playSfx(panelCue, 0.28);
          } else {
            await sleep(280 / speedRef.current);
          }
        } else {
          const hasSpokenWords = /[A-Za-z0-9]/.test(item.line.text);
          if (item.line.type === "sfx" || !hasSpokenWords) {
            const cue = sfxRef.current ? item.line.sfx_cue ?? panelCue : null;
            if (cue) await playSfx(cue, 0.28);
            else await sleep(220 / speedRef.current);
          } else {
            // Fire situational SFX softly alongside dialogue start so it never slows pacing
            const cue = panelCue ?? (sfxRef.current ? item.line.sfx_cue : null);
            if (cue) void playSfx(cue, 0.16);
            await speakLine(item, token);
          }
        }
        if (tokenRef.current !== token) return;
        const next = queueRef.current[i + 1];
        // Crisp, natural pacing: 55ms same-panel bubble switch, 110ms across panel/speaker shifts
        const gap = next && next.panelIndex !== item.panelIndex ? 110 : 55;
        await sleep(gap / speedRef.current);
        i++;
      }
      if (tokenRef.current === token) {
        setPlaying(false);
        ambienceEngine.stop();
        finishedRef.current?.();
      }
    },
    [prefetch, speakLine],
  );

  const stopAudio = useCallback(() => {
    tokenRef.current++;
    handleRef.current?.cancel();
    handleRef.current = null;
    ambienceEngine.stop();
  }, []);

  const pause = useCallback(() => {
    stopAudio();
    setPlaying(false);
  }, [stopAudio]);

  const play = useCallback((from?: number) => void run(from ?? current), [run, current]);

  const jump = useCallback(
    (index: number, autoplay = playing) => {
      const clamped = Math.max(0, Math.min(index, Math.max(0, queueRef.current.length - 1)));
      stopAudio();
      setCurrent(clamped);
      setProgress(0);
      if (autoplay) void run(clamped);
      else setPlaying(false);
    },
    [playing, run, stopAudio],
  );

  const jumpPanel = useCallback(
    (delta: number) => {
      const q = queueRef.current;
      if (!q.length) return;
      const curPanel = q[current]?.panelIndex ?? 0;
      if (delta > 0) {
        const target = q.findIndex((it) => it.panelIndex > curPanel);
        if (target >= 0) jump(target);
      } else {
        // Find the first item of the closest preceding panel
        let prevPanel = -1;
        for (const it of q) {
          if (it.panelIndex < curPanel) prevPanel = it.panelIndex;
        }
        if (prevPanel >= 0) {
          const target = q.findIndex((it) => it.panelIndex === prevPanel);
          if (target >= 0) jump(target);
        } else {
          jump(0);
        }
      }
    },
    [current, jump],
  );

  const reset = useCallback(() => {
    stopAudio();
    setPlaying(false);
    setCurrent(0);
    setProgress(0);
  }, [stopAudio]);

  useEffect(() => () => stopAudio(), [stopAudio]);

  return {
    current,
    playing,
    progress,
    speed,
    setSpeed,
    notice,
    clearNotice: () => setNotice(null),
    play,
    pause,
    jump,
    jumpPanel,
    reset,
  };
}
