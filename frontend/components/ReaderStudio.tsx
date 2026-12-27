"use client";

import { useCallback, useEffect, useMemo, useRef, useState, useSyncExternalStore } from "react";
import {
  editLine,
  getCast,
  getHealth,
  getVoices,
  isBookFile,
  loadSamplePage,
  openBookPage,
  redetectPage,
  resetCast,
  setVoice,
  streamScript,
  uploadBook,
  uploadPage,
} from "@/lib/api";
import { loadBrowserVoices } from "@/lib/speech";
import type {
  BookDoc,
  Cast,
  Health,
  PageDoc,
  QueueItem,
  ReadingDirection,
  ScriptLine,
  VoiceInfo,
} from "@/lib/types";
import { usePlayer, type TtsEngine } from "@/lib/usePlayer";
import { CastPanel } from "./CastPanel";
import { MangaCanvas } from "./MangaCanvas";
import { PanelsGrid } from "./PanelsGrid";
import { ScriptPanel } from "./ScriptPanel";
import { TransportBar } from "./TransportBar";
import { UploadStage } from "./UploadStage";

type Tab = "script" | "cast" | "panels";
type ViewPref = "full" | "zoom";

const VIEW_PREF_KEY = "koma_view_pref";
const viewPrefListeners = new Set<() => void>();

function saveViewPref(pref: ViewPref) {
  try {
    window.localStorage.setItem(VIEW_PREF_KEY, pref);
  } catch {
    /* ignore */
  }
  viewPrefListeners.forEach((cb) => cb());
}

function subscribeViewPref(cb: () => void) {
  viewPrefListeners.add(cb);
  const onStorage = (e: StorageEvent) => {
    if (e.key === VIEW_PREF_KEY) cb();
  };
  window.addEventListener("storage", onStorage);
  return () => {
    viewPrefListeners.delete(cb);
    window.removeEventListener("storage", onStorage);
  };
}

function readViewPref(): ViewPref {
  try {
    return window.localStorage.getItem(VIEW_PREF_KEY) === "full" ? "full" : "zoom";
  } catch {
    return "zoom";
  }
}

export function ReaderStudio() {
  const [health, setHealth] = useState<Health | null>(null);
  const [backendError, setBackendError] = useState<string | null>(null);
  const [voices, setVoices] = useState<VoiceInfo[]>([]);

  const [direction, setDirection] = useState<ReadingDirection>("rtl");
  const [seriesId, setSeriesId] = useState("default");
  const [book, setBook] = useState<BookDoc | null>(null);
  const [bookPageIndex, setBookPageIndex] = useState(0);
  const [switchingPage, setSwitchingPage] = useState(false);
  const [autoNextPage, setAutoNextPage] = useState(true);

  const [page, setPage] = useState<PageDoc | null>(null);
  const [cast, setCast] = useState<Cast | null>(null);

  const [uploading, setUploading] = useState(false);
  const [uploadError, setUploadError] = useState<string | null>(null);

  const [streaming, setStreaming] = useState(false);
  const [streamProgress, setStreamProgress] = useState(0);
  const [streamErrors, setStreamErrors] = useState<string[]>([]);
  const abortRef = useRef<AbortController | null>(null);

  const [tab, setTab] = useState<Tab>("script");
  const [selectedPanel, setSelectedPanel] = useState(0);
  const viewPref = useSyncExternalStore(subscribeViewPref, readViewPref, () => "zoom" as ViewPref);
  const [zoomOverride, setZoomOverride] = useState<boolean | null>(null);
  const [sfxEnabled, setSfxEnabled] = useState(true);
  const [ambienceEnabled, setAmbienceEnabled] = useState(true);
  const [ambienceVolume, setAmbienceVolume] = useState(0.22);
  const [ttsOverride, setTtsOverride] = useState<TtsEngine | null>(null);

  // Ref for auto-advancing to next page in a PDF/CBZ book when current page finishes
  const onPageFinishedRef = useRef<() => void>(() => {});

  // Warm up health, voice catalog, and browser SpeechSynthesis voices
  useEffect(() => {
    getHealth()
      .then((h) => {
        setHealth(h);
        setBackendError(null);
      })
      .catch((e: unknown) => setBackendError(e instanceof Error ? e.message : "Backend unreachable"));
    getVoices()
      .then(setVoices)
      .catch(() => {});
    loadBrowserVoices();
    if (typeof window !== "undefined" && "speechSynthesis" in window) {
      window.speechSynthesis.onvoiceschanged = () => loadBrowserVoices();
    }
  }, []);

  // Build flat reading-order playback queue from extracted scripts
  const queue = useMemo<QueueItem[]>(() => {
    if (!page) return [];
    const items: QueueItem[] = [];
    const ordered = [...page.scripts].sort((a, b) => a.panel_index - b.panel_index);
    for (const ps of ordered) {
      const ambience = ps.panel_ambience || "quiet_indoor";
      const sfxEvents = ps.sfx_events ?? [];
      if (ps.lines.length === 0) {
        items.push({
          key: `${ps.panel_index}:-1`,
          panelIndex: ps.panel_index,
          lineIndex: -1,
          line: null,
          mood: ps.panel_mood,
          ambience,
          sfxEvents,
        });
      } else {
        ps.lines.forEach((line, li) => {
          items.push({
            key: `${ps.panel_index}:${li}`,
            panelIndex: ps.panel_index,
            lineIndex: li,
            line,
            mood: ps.panel_mood,
            ambience,
            sfxEvents,
          });
        });
      }
    }
    return items;
  }, [page]);

  const serverTtsEngine: "gemini" | "kokoro" | "edge" | null =
    health?.tts_mode === "gemini"
      ? "gemini"
      : health?.tts_mode === "kokoro"
        ? "kokoro"
        : health?.tts_mode === "edge"
          ? "edge"
          : null;
  const effectiveTtsMode: TtsEngine =
    ttsOverride && (ttsOverride === "browser" || ttsOverride === serverTtsEngine)
      ? ttsOverride
      : serverTtsEngine ?? "browser";

  const zoomed = zoomOverride !== null ? zoomOverride : viewPref === "zoom";

  const handleChangeViewPref = useCallback((pref: ViewPref) => {
    saveViewPref(pref);
    setZoomOverride(null);
  }, []);

  const handleToggleZoom = useCallback(() => {
    setZoomOverride((cur) => {
      const currentlyZoomed = cur !== null ? cur : viewPref === "zoom";
      return !currentlyZoomed;
    });
  }, [viewPref]);

  const player = usePlayer({
    queue,
    pageId: page?.page_id ?? null,
    cast,
    ttsMode: effectiveTtsMode,
    streaming,
    sfxEnabled,
    ambienceEnabled,
    ambienceVolume,
    onFinished: () => onPageFinishedRef.current(),
  });

  const activeItem = queue[player.current] ?? null;
  const activePanelIndex = activeItem ? activeItem.panelIndex : selectedPanel;

  const startScriptStream = useCallback(
    async (targetPage: PageDoc, autoPlayOnFirstPanel = false) => {
      abortRef.current?.abort();
      const ac = new AbortController();
      abortRef.current = ac;
      player.reset();
      setStreaming(true);
      setStreamProgress(0);
      setStreamErrors([]);
      setTab("script");

      let startedAutoPlay = false;

      try {
        await streamScript(
          targetPage.page_id,
          {
            onStart: (d) => {
              setCast(d.cast);
              setPage((prev) =>
                prev && prev.page_id === targetPage.page_id
                  ? { ...prev, scripts: [], script_status: "running", vlm_mode: d.vlm_mode }
                  : prev,
              );
            },
            onPanel: (d) => {
              setCast(d.cast);
              setStreamProgress((n) => n + 1);
              if (d.error) setStreamErrors((errs) => [...errs, `Panel ${d.script.panel_index + 1}: ${d.error}`]);
              setPage((prev) => {
                if (!prev || prev.page_id !== targetPage.page_id) return prev;
                const filtered = prev.scripts.filter((s) => s.panel_index !== d.script.panel_index);
                return { ...prev, scripts: [...filtered, d.script] };
              });
              if (autoPlayOnFirstPanel && !startedAutoPlay) {
                startedAutoPlay = true;
                setZoomOverride(null);
                setTimeout(() => player.play(0), 60);
              }
            },
            onDone: (d) => {
              setPage(d.page);
              setStreaming(false);
            },
            onError: (msg) => {
              setStreamErrors((errs) => [...errs, msg]);
              setStreaming(false);
            },
          },
          ac.signal,
        );
      } catch (e: unknown) {
        if ((e as { name?: string })?.name !== "AbortError") {
          setStreamErrors((errs) => [...errs, e instanceof Error ? e.message : "Script stream interrupted"]);
        }
      } finally {
        setStreaming(false);
      }
    },
    [player],
  );

  const loadNewPage = useCallback(
    async (loader: () => Promise<PageDoc>) => {
      abortRef.current?.abort();
      player.reset();
      setUploading(true);
      setUploadError(null);
      try {
        const doc = await loader();
        setBook(null);
        setBookPageIndex(0);
        setPage(doc);
        setSelectedPanel(0);
        setZoomOverride(null);
        const c = await getCast(doc.series_id).catch(() => null);
        if (c) setCast(c);
        void startScriptStream(doc);
      } catch (e: unknown) {
        setUploadError(e instanceof Error ? e.message : "Upload failed");
      } finally {
        setUploading(false);
      }
    },
    [player, startScriptStream],
  );

  const loadNewBook = useCallback(
    async (file: File) => {
      abortRef.current?.abort();
      player.reset();
      setUploading(true);
      setUploadError(null);
      try {
        const res = await uploadBook(file, direction, seriesId || "default");
        setBook(res.book);
        setBookPageIndex(res.page_index);
        setPage(res.page);
        setSelectedPanel(0);
        setZoomOverride(null);
        const c = await getCast(res.book.series_id).catch(() => null);
        if (c) setCast(c);
        void startScriptStream(res.page);
      } catch (e: unknown) {
        setUploadError(e instanceof Error ? e.message : "Failed to open PDF/CBZ archive");
      } finally {
        setUploading(false);
      }
    },
    [direction, seriesId, player, startScriptStream],
  );

  const goToBookPage = useCallback(
    async (
      targetIndex: number,
      opts?: { autoplay?: boolean; forceDirection?: ReadingDirection; bookOverride?: BookDoc },
    ) => {
      const activeBook = opts?.bookOverride ?? book;
      if (!activeBook) return;
      if (targetIndex < 0 || targetIndex >= activeBook.page_count) return;
      abortRef.current?.abort();
      player.reset();
      setSwitchingPage(true);
      setStreamErrors([]);
      try {
        const res = await openBookPage(activeBook.book_id, targetIndex, opts?.forceDirection);
        setBook(res.book);
        setBookPageIndex(res.page_index);
        setPage(res.page);
        setSelectedPanel(0);
        setZoomOverride(null);
        const c = await getCast(res.book.series_id).catch(() => null);
        if (c) setCast(c);

        if (
          res.page.scripts.length > 0 &&
          res.page.script_status === "done" &&
          (!health || res.page.vlm_mode === health.vlm_mode)
        ) {
          // Reuse cached script when flipping back to an already-analyzed page
          if (opts?.autoplay) {
            setTimeout(() => player.play(0), 80);
          }
        } else {
          void startScriptStream(res.page, Boolean(opts?.autoplay));
        }
      } catch (e: unknown) {
        setStreamErrors([e instanceof Error ? e.message : "Failed to load page"]);
      } finally {
        setSwitchingPage(false);
      }
    },
    [book, health, player, startScriptStream],
  );

  // Background pre-transcription of Page N+1 in a PDF/CBZ while the user reads Page N,
  // so turning to the next page (manually or via Auto-Next) is instantaneous!
  const prefetchedKeyRef = useRef<string | null>(null);
  useEffect(() => {
    if (!book || streaming || switchingPage) return;
    const nextIdx = bookPageIndex + 1;
    if (nextIdx >= book.page_count) return;
    const key = `${book.book_id}:${nextIdx}:${book.reading_direction}`;
    if (prefetchedKeyRef.current === key) return;
    prefetchedKeyRef.current = key;

    const ac = new AbortController();
    const timer = setTimeout(() => {
      openBookPage(book.book_id, nextIdx)
        .then((res) => {
          if (ac.signal.aborted) return;
          if (res.page.scripts.length > 0 && res.page.script_status === "done") return;
          return streamScript(res.page.page_id, {}, ac.signal);
        })
        .catch(() => {
          /* silent background warm-up */
        });
    }, 600);
    return () => {
      clearTimeout(timer);
      ac.abort();
    };
  }, [book, bookPageIndex, streaming, switchingPage]);
  useEffect(() => {
    onPageFinishedRef.current = () => {
      if (book && autoNextPage && bookPageIndex + 1 < book.page_count) {
        void goToBookPage(bookPageIndex + 1, { autoplay: true });
      }
    };
  }, [book, autoNextPage, bookPageIndex, goToBookPage]);

  const handleUploadFile = (file: File) => {
    if (isBookFile(file)) {
      void loadNewBook(file);
    } else {
      void loadNewPage(() => uploadPage(file, direction, seriesId || "default"));
    }
  };

  const handleLoadSample = (kind: "single" | "spread") =>
    void loadNewPage(() => loadSamplePage(kind, direction, seriesId || "default"));

  const handleFlipDirection = async (nextDir: ReadingDirection) => {
    setDirection(nextDir);
    if (!page || page.reading_direction === nextDir) return;
    if (book) {
      await goToBookPage(bookPageIndex, { forceDirection: nextDir });
    } else {
      await loadNewPage(() => redetectPage(page.page_id, nextDir));
    }
  };

  const handleSelectPanel = (panelIndex: number) => {
    setSelectedPanel(panelIndex);
    const qi = queue.findIndex((q) => q.panelIndex === panelIndex);
    if (qi >= 0) player.jump(qi, player.playing);
  };

  const handlePlay = useCallback(() => {
    setZoomOverride(null);
    player.play();
  }, [player]);

  const handleJumpToQueue = useCallback(
    (idx: number) => {
      setZoomOverride(null);
      player.jump(idx, true);
    },
    [player],
  );

  const handleEditLine = async (
    panelIndex: number,
    lineIndex: number,
    patch: Partial<Pick<ScriptLine, "text" | "emotion" | "intensity" | "delivery" | "speaker">>,
  ) => {
    if (!page) return;
    const updated = await editLine(page.page_id, panelIndex, lineIndex, patch);
    setPage(updated);
    const c = await getCast(updated.series_id).catch(() => null);
    if (c) setCast(c);
  };

  const handleChangeVoice = async (name: string, voiceId: string) => {
    if (!page) return;
    const updated = await setVoice(page.series_id, name, voiceId);
    setCast(updated);
  };

  const handleResetCast = async () => {
    if (!page) return;
    await resetCast(page.series_id);
    setCast({ series_id: page.series_id, members: {} });
  };

  const closeCurrent = () => {
    abortRef.current?.abort();
    player.reset();
    setPage(null);
    setBook(null);
    setBookPageIndex(0);
  };

  // Keyboard shortcuts: Space = play/pause, Z/Esc = zoom, Left/Right = lines, Shift+Left/Right = panels, [ / ] = book pages
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      const tag = (e.target as HTMLElement | null)?.tagName;
      if (tag === "INPUT" || tag === "TEXTAREA" || tag === "SELECT") return;
      if (!page) return;
      if (e.code === "KeyZ") {
        e.preventDefault();
        handleToggleZoom();
        return;
      }
      if (e.code === "Escape") {
        setZoomOverride(false);
        return;
      }
      if (book && !switchingPage) {
        if (e.key === "[" && bookPageIndex > 0) {
          e.preventDefault();
          void goToBookPage(bookPageIndex - 1);
          return;
        }
        if (e.key === "]" && bookPageIndex + 1 < book.page_count) {
          e.preventDefault();
          void goToBookPage(bookPageIndex + 1);
          return;
        }
      }
      if (queue.length === 0) return;
      if (e.code === "Space") {
        e.preventDefault();
        if (player.playing) player.pause();
        else handlePlay();
      } else if (e.code === "ArrowRight") {
        e.preventDefault();
        if (e.shiftKey) player.jumpPanel(1);
        else player.jump(player.current + 1);
      } else if (e.code === "ArrowLeft") {
        e.preventDefault();
        if (e.shiftKey) player.jumpPanel(-1);
        else player.jump(player.current - 1);
      }
    };
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, [page, book, bookPageIndex, switchingPage, queue.length, player, handlePlay, handleToggleZoom, goToBookPage]);

  return (
    <div className="flex flex-col h-screen overflow-hidden bg-[#09090d] text-zinc-100">
      {/* Top Studio Header */}
      <header className="shrink-0 border-b border-zinc-800/90 bg-zinc-950/95 px-4 py-2.5 flex flex-wrap items-center justify-between gap-3">
        <div className="flex items-center gap-3 min-w-0">
          <button type="button" onClick={closeCurrent} className="flex items-center gap-2.5 text-left group shrink-0">
            <div className="h-8 w-8 rounded-lg bg-gradient-to-br from-rose-500 to-violet-600 flex items-center justify-center font-black text-sm text-white shadow-md shadow-rose-500/20">
              駒
            </div>
            <div>
              <div className="text-sm font-bold tracking-tight text-white group-hover:text-rose-300 transition">
                KOMA VOICE
              </div>
              <div className="text-[10px] uppercase tracking-widest text-zinc-500">Emotional Manga Reader</div>
            </div>
          </button>

          {/* Multi-page PDF / CBZ Book Navigator */}
          {book ? (
            <div className="flex items-center gap-2 pl-2 border-l border-zinc-800 text-xs min-w-0">
              <span className="rounded bg-violet-500/15 border border-violet-500/35 px-1.5 py-0.5 font-mono text-[10px] uppercase text-violet-300 shrink-0">
                {book.kind}
              </span>
              <span className="hidden xl:inline font-medium text-zinc-200 truncate max-w-[180px]" title={book.title}>
                {book.title}
              </span>
              <div className="inline-flex items-center gap-1 rounded-lg border border-zinc-800 bg-zinc-900 p-0.5">
                <button
                  type="button"
                  disabled={switchingPage || bookPageIndex <= 0}
                  onClick={() => void goToBookPage(bookPageIndex - 1)}
                  title="Previous page ([)"
                  className="px-2 py-1 rounded text-zinc-300 hover:bg-zinc-800 hover:text-white disabled:opacity-35 transition"
                >
                  ◀
                </button>
                <select
                  disabled={switchingPage}
                  value={bookPageIndex}
                  onChange={(e) => void goToBookPage(Number(e.target.value))}
                  aria-label="Select page"
                  className="bg-transparent px-1 py-0.5 text-xs font-mono text-zinc-100 focus:outline-none cursor-pointer"
                >
                  {Array.from({ length: book.page_count }, (_, idx) => (
                    <option key={idx} value={idx} className="bg-zinc-900 text-zinc-100">
                      Page {idx + 1} / {book.page_count}
                    </option>
                  ))}
                </select>
                <button
                  type="button"
                  disabled={switchingPage || bookPageIndex + 1 >= book.page_count}
                  onClick={() => void goToBookPage(bookPageIndex + 1)}
                  title="Next page (])"
                  className="px-2 py-1 rounded text-zinc-300 hover:bg-zinc-800 hover:text-white disabled:opacity-35 transition"
                >
                  ▶
                </button>
              </div>
              <button
                type="button"
                onClick={() => setAutoNextPage((v) => !v)}
                title="Automatically flip to the next page and continue reading aloud"
                className={`hidden sm:inline-flex rounded-md border px-2 py-1 text-[11px] font-medium transition ${
                  autoNextPage
                    ? "border-emerald-500/40 bg-emerald-500/15 text-emerald-300"
                    : "border-zinc-800 bg-zinc-900 text-zinc-400"
                }`}
              >
                Auto-Next
              </button>
            </div>
          ) : (
            /* Health pills when not viewing a book */
            <div className="hidden md:flex items-center gap-1.5 pl-2 border-l border-zinc-800 text-[11px]">
              {health ? (
                <>
                  <StatusPill label={`Panels: ${health.panel_detector}`} tone="neutral" />
                  <StatusPill
                    label={
                      health.vlm_mode === "gemini"
                        ? `VLM: ${health.vlm_model}`
                        : health.vlm_mode === "ocr"
                          ? "OCR: PP-OCRv5 EN"
                          : "VLM: Mock"
                    }
                    tone={health.vlm_mode === "mock" ? "amber" : "emerald"}
                  />
                  <StatusPill
                    label={
                      health.tts_mode === "gemini"
                        ? "TTS: Gemini"
                        : health.tts_mode === "kokoro"
                          ? "TTS: Kokoro Anime Dub"
                          : health.tts_mode === "edge"
                            ? "TTS: Azure Neural"
                            : "TTS: Browser Speech"
                    }
                    tone={health.tts_mode === "browser" ? "neutral" : "violet"}
                  />
                </>
              ) : backendError ? (
                <StatusPill label={`Backend offline (${backendError})`} tone="red" />
              ) : (
                <StatusPill label="Connecting to backend..." tone="neutral" />
              )}
            </div>
          )}
        </div>

        {/* Active page controls */}
        {page && (
          <div className="flex items-center gap-2 text-xs">
            <div className="inline-flex rounded-lg bg-zinc-900 p-0.5 border border-zinc-800">
              <button
                type="button"
                disabled={uploading || streaming || switchingPage}
                onClick={() => void handleFlipDirection("rtl")}
                className={`px-2.5 py-1 rounded-md font-medium transition ${
                  page.reading_direction === "rtl"
                    ? "bg-rose-500 text-white"
                    : "text-zinc-400 hover:text-zinc-200"
                }`}
              >
                ◀ RTL
              </button>
              <button
                type="button"
                disabled={uploading || streaming || switchingPage}
                onClick={() => void handleFlipDirection("ltr")}
                className={`px-2.5 py-1 rounded-md font-medium transition ${
                  page.reading_direction === "ltr"
                    ? "bg-rose-500 text-white"
                    : "text-zinc-400 hover:text-zinc-200"
                }`}
              >
                LTR ▶
              </button>
            </div>

            <button
              type="button"
              onClick={closeCurrent}
              className="rounded-lg border border-zinc-700 bg-zinc-900 hover:border-zinc-500 px-3 py-1.5 font-medium text-zinc-200 transition"
            >
              + Open File
            </button>
          </div>
        )}
      </header>

      {/* Main Content */}
      {!page ? (
        <UploadStage
          direction={direction}
          onDirectionChange={setDirection}
          seriesId={seriesId}
          onSeriesChange={setSeriesId}
          busy={uploading}
          error={uploadError || (backendError ? `Cannot reach FastAPI backend: ${backendError}` : null)}
          health={health}
          onUploadFile={handleUploadFile}
          onLoadSample={handleLoadSample}
        />
      ) : (
        <>
          <div className="flex-1 min-h-0 grid grid-cols-1 lg:grid-cols-[1fr_420px] xl:grid-cols-[1fr_460px] relative">
            {switchingPage && (
              <div className="absolute inset-0 z-30 bg-black/60 backdrop-blur-xs flex items-center justify-center">
                <div className="rounded-xl border border-zinc-700 bg-zinc-950 px-5 py-3 text-sm text-zinc-100 shadow-2xl">
                  Loading page &amp; detecting panels...
                </div>
              </div>
            )}

            {/* Left: Synced Manga Canvas */}
            <MangaCanvas
              page={page}
              activeItem={activeItem}
              activePanelIndex={activePanelIndex}
              playing={player.playing}
              progress={player.progress}
              viewPref={viewPref}
              zoomed={zoomed}
              onChangeViewPref={handleChangeViewPref}
              onToggleZoom={handleToggleZoom}
              onSelectPanel={handleSelectPanel}
              onPrevPanel={() => player.jumpPanel(-1)}
              onNextPanel={() => player.jumpPanel(1)}
            />

            {/* Right: Inspector Tabs */}
            <aside className="flex flex-col min-h-0 border-l border-zinc-800/90 bg-zinc-950/85">
              <div className="grid grid-cols-3 border-b border-zinc-800/90 text-xs font-medium">
                {(
                  [
                    ["script", `Script (${page.scripts.reduce((n, s) => n + s.lines.length, 0)})`],
                    ["cast", `Cast (${cast ? Object.keys(cast.members).length : 0})`],
                    ["panels", `Panels (${page.panels.length})`],
                  ] as [Tab, string][]
                ).map(([id, label]) => (
                  <button
                    key={id}
                    type="button"
                    onClick={() => setTab(id)}
                    className={`py-2.5 text-center border-b-2 transition ${
                      tab === id
                        ? "border-rose-500 text-white bg-zinc-900/50"
                        : "border-transparent text-zinc-400 hover:text-zinc-200"
                    }`}
                  >
                    {label}
                  </button>
                ))}
              </div>

              {tab === "script" && (
                <ScriptPanel
                  page={page}
                  cast={cast}
                  queue={queue}
                  activeQueueIndex={player.current}
                  streaming={streaming}
                  streamProgress={streamProgress}
                  streamErrors={streamErrors}
                  onGenerate={() => void startScriptStream(page)}
                  onJumpToQueue={handleJumpToQueue}
                  onEditLine={handleEditLine}
                />
              )}
              {tab === "cast" && (
                <CastPanel
                  cast={cast}
                  voices={voices}
                  ttsMode={effectiveTtsMode}
                  onChangeVoice={handleChangeVoice}
                  onResetCast={handleResetCast}
                />
              )}
              {tab === "panels" && (
                <PanelsGrid
                  page={page}
                  activePanelIndex={activePanelIndex}
                  onSelectPanel={handleSelectPanel}
                />
              )}
            </aside>
          </div>

          <TransportBar
            queue={queue}
            current={player.current}
            playing={player.playing}
            speed={player.speed}
            sfxEnabled={sfxEnabled}
            ambienceEnabled={ambienceEnabled}
            ambienceVolume={ambienceVolume}
            ttsMode={effectiveTtsMode}
            serverTtsEngine={serverTtsEngine}
            panelCount={page.panels.length}
            notice={player.notice}
            onPlay={handlePlay}
            onPause={player.pause}
            onPrevPanel={() => player.jumpPanel(-1)}
            onNextPanel={() => player.jumpPanel(1)}
            onPrevLine={() => player.jump(player.current - 1)}
            onNextLine={() => player.jump(player.current + 1)}
            onSpeedChange={player.setSpeed}
            onToggleSfx={() => setSfxEnabled((v) => !v)}
            onToggleAmbience={() => setAmbienceEnabled((v) => !v)}
            onAmbienceVolumeChange={setAmbienceVolume}
            onToggleTtsMode={() =>
              setTtsOverride(effectiveTtsMode === "browser" ? serverTtsEngine : "browser")
            }
            onDismissNotice={player.clearNotice}
          />
        </>
      )}
    </div>
  );
}

function StatusPill({
  label,
  tone,
}: {
  label: string;
  tone: "neutral" | "emerald" | "amber" | "violet" | "red";
}) {
  const styles = {
    neutral: "border-zinc-800 bg-zinc-900 text-zinc-300",
    emerald: "border-emerald-500/30 bg-emerald-500/10 text-emerald-300",
    amber: "border-amber-500/30 bg-amber-500/10 text-amber-300",
    violet: "border-violet-500/30 bg-violet-500/10 text-violet-300",
    red: "border-red-500/40 bg-red-500/10 text-red-300",
  }[tone];
  return <span className={`rounded-full border px-2.5 py-0.5 font-mono ${styles}`}>{label}</span>;
}
