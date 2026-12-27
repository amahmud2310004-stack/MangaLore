"use client";
/* eslint-disable @next/next/no-img-element */

import { useEffect, useMemo, useRef, useState } from "react";
import { fileUrl } from "@/lib/api";
import { emotionStyle, LINE_TYPE_ICON } from "@/lib/emotion";
import type { PageDoc, Panel, QueueItem } from "@/lib/types";

interface Props {
  page: PageDoc;
  activeItem: QueueItem | null;
  activePanelIndex: number;
  playing: boolean;
  progress: number;
  viewPref: "full" | "zoom";
  zoomed: boolean;
  onChangeViewPref: (pref: "full" | "zoom") => void;
  onToggleZoom: () => void;
  onSelectPanel: (panelIndex: number) => void;
  onPrevPanel: () => void;
  onNextPanel: () => void;
}

export function MangaCanvas({
  page,
  activeItem,
  activePanelIndex,
  playing,
  progress,
  viewPref,
  zoomed,
  onChangeViewPref,
  onToggleZoom,
  onSelectPanel,
  onPrevPanel,
  onNextPanel,
}: Props) {
  const stageRef = useRef<HTMLDivElement>(null);
  const [stage, setStage] = useState({ w: 0, h: 0 });

  // Clean manga presentation by default: no numbers or debug outlines over the artwork.
  const [spotlight, setSpotlight] = useState(true);
  const [showDebugBoxes, setShowDebugBoxes] = useState(false);
  const [showPadded, setShowPadded] = useState(false);
  const [showFlow, setShowFlow] = useState(false);
  const [hovered, setHovered] = useState<number | null>(null);

  useEffect(() => {
    const el = stageRef.current;
    if (!el) return;
    const update = () => setStage({ w: el.clientWidth, h: el.clientHeight });
    update();
    const ro = new ResizeObserver(update);
    ro.observe(el);
    return () => ro.disconnect();
  }, []);

  const activePanel: Panel | undefined = page.panels[activePanelIndex] ?? page.panels[0];
  const activeLine = activeItem?.line ?? null;
  const emo = emotionStyle(activeLine?.emotion ?? "calm");
  const maskId = `spotlight-mask-${page.page_id}`;

  const strokeScale = Math.max(2, Math.round(Math.max(page.width, page.height) / 360));
  const badgeR = Math.max(16, Math.round(Math.min(page.width, page.height) / 46));

  // Smooth full-page camera transform:
  // - zoomed=true: fully zooms the page onto the active panel so it fills the viewport
  // - zoomed=false: fits the entire manga page centered inside the viewport
  const camera = useMemo(() => {
    if (stage.w <= 0 || stage.h <= 0) return null;

    if (zoomed && activePanel) {
      const [bx1, by1, bx2, by2] = activePanel.bbox_px;
      const bw = Math.max(1, bx2 - bx1);
      const bh = Math.max(1, by2 - by1);
      // 2% panel-relative breathing room (clamped to page bounds) keeps overflowing speech bubbles visible
      const x1 = Math.max(0, bx1 - bw * 0.02);
      const y1 = Math.max(0, by1 - bh * 0.02);
      const x2 = Math.min(page.width, bx2 + bw * 0.02);
      const y2 = Math.min(page.height, by2 + bh * 0.02);
      const tw = Math.max(1, x2 - x1);
      const th = Math.max(1, y2 - y1);
      const pad = 14;
      const scale = Math.min((stage.w - pad * 2) / tw, (stage.h - pad * 2) / th);
      const cx = (x1 + x2) / 2;
      const cy = (y1 + y2) / 2;
      return {
        scale,
        tx: stage.w / 2 - cx * scale,
        ty: stage.h / 2 - cy * scale,
      };
    }

    const pad = 20;
    const scale = Math.min((stage.w - pad * 2) / page.width, (stage.h - pad * 2) / page.height);
    return {
      scale,
      tx: (stage.w - page.width * scale) / 2,
      ty: (stage.h - page.height * scale) / 2,
    };
  }, [stage.w, stage.h, zoomed, activePanel, page.width, page.height]);

  const showSpotlight = spotlight && (zoomed || playing);

  return (
    <div className="flex flex-col h-full min-h-0 bg-halftone relative">
      {/* Canvas toolbar */}
      <div className="flex flex-wrap items-center justify-between gap-2 border-b border-zinc-800/80 bg-zinc-950/90 px-4 py-2 text-xs z-10">
        <div className="flex flex-wrap items-center gap-2">
          {/* User View Preference (Full Page vs Auto-Zoom — saved in browser) */}
          <div
            className="inline-flex rounded-lg bg-zinc-900 p-0.5 border border-zinc-800"
            title="Choose your preferred reading view: stay on Full Page or Auto-Zoom each spoken panel"
          >
            <button
              type="button"
              onClick={() => onChangeViewPref("full")}
              className={`px-2.5 py-1 rounded-md font-medium transition ${
                viewPref === "full" ? "bg-zinc-100 text-zinc-950 shadow-sm" : "text-zinc-400 hover:text-zinc-200"
              }`}
            >
              Full Page
            </button>
            <button
              type="button"
              onClick={() => onChangeViewPref("zoom")}
              className={`px-2.5 py-1 rounded-md font-medium transition ${
                viewPref === "zoom" ? "bg-rose-500 text-white shadow-sm" : "text-zinc-400 hover:text-zinc-200"
              }`}
            >
              Auto-Zoom
            </button>
          </div>

          {/* One-tap manual zoom peek regardless of preference */}
          <button
            type="button"
            onClick={onToggleZoom}
            title="Zoom in/out of the active panel anytime (Z or double-click panel)"
            className={`rounded-md border px-2.5 py-1 text-[11px] font-medium transition ${
              zoomed !== (viewPref === "zoom")
                ? "border-sky-500/50 bg-sky-500/15 text-sky-200"
                : "border-zinc-800 bg-zinc-900 text-zinc-300 hover:border-zinc-600 hover:text-white"
            }`}
          >
            {zoomed ? "⊞ Unzoom" : "🔍 Zoom Panel"}
          </button>

          <span className="hidden sm:inline text-zinc-500 font-mono">
            {page.width}×{page.height} · {page.panels.length} panels
            {page.is_spread ? " · SPREAD" : ""} · {page.reading_direction.toUpperCase()}
          </span>
        </div>

        <div className="flex flex-wrap items-center gap-1.5">
          <ToggleChip active={spotlight} onClick={() => setSpotlight((v) => !v)} label="Spotlight" />
          <ToggleChip active={showDebugBoxes} onClick={() => setShowDebugBoxes((v) => !v)} label="Debug #s" />
          <ToggleChip active={showPadded} onClick={() => setShowPadded((v) => !v)} label="3% Pad" />
          <ToggleChip active={showFlow} onClick={() => setShowFlow((v) => !v)} label="Order Path" />
        </div>
      </div>

      {/* Animated Camera Stage */}
      <div ref={stageRef} className="flex-1 min-h-0 relative overflow-hidden select-none">
        {camera && (
          <div
            style={{
              width: page.width,
              height: page.height,
              transformOrigin: "0 0",
              transform: `translate3d(${camera.tx}px, ${camera.ty}px, 0) scale(${camera.scale})`,
              transition: "transform 360ms cubic-bezier(0.22, 1, 0.36, 1)",
              willChange: "transform",
            }}
            className="absolute top-0 left-0 shadow-2xl shadow-black/80 bg-white"
          >
            <img
              src={fileUrl(page.image_url)}
              alt={page.filename}
              width={page.width}
              height={page.height}
              className="block w-full h-full pointer-events-none"
              draggable={false}
            />

            {/* Exact pixel-aligned SVG overlay */}
            <svg
              viewBox={`0 0 ${page.width} ${page.height}`}
              className="absolute inset-0 w-full h-full"
              preserveAspectRatio="none"
            >
              <defs>
                <mask id={maskId}>
                  <rect x="0" y="0" width={page.width} height={page.height} fill="white" />
                  {activePanel && (
                    <rect
                      x={activePanel.bbox_px[0]}
                      y={activePanel.bbox_px[1]}
                      width={activePanel.bbox_px[2] - activePanel.bbox_px[0]}
                      height={activePanel.bbox_px[3] - activePanel.bbox_px[1]}
                      rx={4}
                      fill="black"
                    />
                  )}
                </mask>
                <filter id="panelGlow" x="-15%" y="-15%" width="130%" height="130%">
                  <feGaussianBlur stdDeviation={strokeScale * 1.8} result="blur" />
                  <feMerge>
                    <feMergeNode in="blur" />
                    <feMergeNode in="SourceGraphic" />
                  </feMerge>
                </filter>
              </defs>

              {/* Spotlight dimming scrim around surrounding panels */}
              {showSpotlight && activePanel && (
                <rect
                  x="0"
                  y="0"
                  width={page.width}
                  height={page.height}
                  fill="rgba(6, 6, 11, 0.78)"
                  mask={`url(#${maskId})`}
                  className="pointer-events-none"
                />
              )}

              {/* Optional reading-order connector polyline */}
              {showFlow && page.panels.length > 1 && (
                <polyline
                  points={page.panels
                    .map((p) => `${(p.bbox_px[0] + p.bbox_px[2]) / 2},${(p.bbox_px[1] + p.bbox_px[3]) / 2}`)
                    .join(" ")}
                  fill="none"
                  stroke="#fb7185"
                  strokeWidth={strokeScale * 1.1}
                  strokeDasharray={`${strokeScale * 3} ${strokeScale * 2}`}
                  strokeOpacity={0.85}
                  className="pointer-events-none"
                />
              )}

              {/* Clickable panel hit regions & optional debug overlays */}
              {page.panels.map((p) => {
                const [x1, y1, x2, y2] = p.bbox_px;
                const [cx1, cy1, cx2, cy2] = p.crop_box_px;
                const isActive = p.index === activePanelIndex;
                const isHover = hovered === p.index;
                const badgeX = page.reading_direction === "rtl" ? x2 - badgeR - 6 : x1 + badgeR + 6;
                const badgeY = y1 + badgeR + 6;

                return (
                  <g
                    key={p.index}
                    onClick={() => onSelectPanel(p.index)}
                    onDoubleClick={() => {
                      onSelectPanel(p.index);
                      onToggleZoom();
                    }}
                    onMouseEnter={() => setHovered(p.index)}
                    onMouseLeave={() => setHovered((cur) => (cur === p.index ? null : cur))}
                    className="cursor-pointer"
                  >
                    {/* Clickable hit target covering the panel */}
                    <rect
                      x={x1}
                      y={y1}
                      width={x2 - x1}
                      height={y2 - y1}
                      fill={isHover && !zoomed ? "rgba(244, 63, 94, 0.08)" : "transparent"}
                    />

                    {/* Optional 3% padded crop outline */}
                    {showPadded && (
                      <rect
                        x={cx1}
                        y={cy1}
                        width={cx2 - cx1}
                        height={cy2 - cy1}
                        fill="none"
                        stroke="#38bdf8"
                        strokeWidth={strokeScale * 0.75}
                        strokeDasharray={`${strokeScale * 2} ${strokeScale * 2}`}
                        strokeOpacity={isActive ? 0.95 : 0.45}
                        className="pointer-events-none"
                      />
                    )}

                    {/* Optional debug panel outline (or subtle hover outline in full-page view) */}
                    {(showDebugBoxes || (isHover && !zoomed)) && !isActive && (
                      <rect
                        x={x1}
                        y={y1}
                        width={x2 - x1}
                        height={y2 - y1}
                        rx={3}
                        fill="none"
                        stroke={isHover ? "rgba(255,255,255,0.85)" : "rgba(244, 63, 94, 0.55)"}
                        strokeWidth={isHover ? strokeScale : strokeScale * 0.75}
                      />
                    )}

                    {/* Active panel emotion-colored border (clean, no numbers on art) */}
                    {isActive && (zoomed || playing || showDebugBoxes) && (
                      <rect
                        x={x1}
                        y={y1}
                        width={x2 - x1}
                        height={y2 - y1}
                        rx={4}
                        fill="none"
                        stroke={emo.ring}
                        strokeWidth={zoomed ? strokeScale * 1.1 : strokeScale * 1.6}
                        filter="url(#panelGlow)"
                        className={playing ? "animate-panel-pulse" : ""}
                      />
                    )}

                    {/* Numbered badge ONLY when Debug #s toggle is explicitly turned on */}
                    {showDebugBoxes && (
                      <g className="pointer-events-none">
                        <circle
                          cx={badgeX}
                          cy={badgeY}
                          r={badgeR}
                          fill={isActive ? emo.hex : "rgba(9, 9, 13, 0.86)"}
                          stroke={isActive ? "#ffffff" : "rgba(255,255,255,0.45)"}
                          strokeWidth={Math.max(1.5, strokeScale * 0.5)}
                        />
                        <text
                          x={badgeX}
                          y={badgeY}
                          textAnchor="middle"
                          dominantBaseline="central"
                          fill="#ffffff"
                          fontSize={badgeR * 1.1}
                          fontWeight="700"
                          fontFamily="monospace"
                        >
                          {p.index + 1}
                        </text>
                      </g>
                    )}
                  </g>
                );
              })}
            </svg>
          </div>
        )}

        {/* Floating HUD controls while zoomed into a panel */}
        {zoomed && (
          <>
            <button
              type="button"
              onClick={onToggleZoom}
              title="Zoom out to full page (Z / Esc)"
              className="absolute top-3 left-3 z-10 inline-flex items-center gap-1.5 rounded-full bg-zinc-950/85 hover:bg-zinc-900 border border-white/15 backdrop-blur px-3 py-1.5 text-xs font-medium text-zinc-100 shadow-lg transition"
            >
              <span>⊞</span> Full Page
            </button>
            <button
              type="button"
              onClick={onPrevPanel}
              title="Previous panel"
              className="absolute left-3 top-1/2 -translate-y-1/2 z-10 rounded-full bg-zinc-950/75 hover:bg-zinc-900 text-white w-10 h-10 flex items-center justify-center border border-white/15 backdrop-blur text-lg shadow-lg transition"
            >
              ‹
            </button>
            <button
              type="button"
              onClick={onNextPanel}
              title="Next panel"
              className="absolute right-3 top-1/2 -translate-y-1/2 z-10 rounded-full bg-zinc-950/75 hover:bg-zinc-900 text-white w-10 h-10 flex items-center justify-center border border-white/15 backdrop-blur text-lg shadow-lg transition"
            >
              ›
            </button>
          </>
        )}
      </div>

      {/* Synced Live Subtitle Dock */}
      <div className="border-t border-zinc-800/90 bg-zinc-950/95 backdrop-blur px-4 py-3 z-10">
        {activeLine ? (
          <div className="max-w-3xl mx-auto space-y-2">
            <div className="flex flex-wrap items-center gap-2 text-xs">
              <span className="font-semibold text-white">
                {LINE_TYPE_ICON[activeLine.type] ?? "💬"} {activeLine.speaker}
              </span>
              <span className={`rounded-full border px-2 py-0.5 font-medium capitalize ${emo.chip}`}>
                {activeLine.emotion} · {Math.round(activeLine.intensity * 100)}%
              </span>
              {activeLine.delivery && (
                <span className="text-zinc-400 italic truncate max-w-md">{activeLine.delivery}</span>
              )}
              {activeLine.sfx_cue && (
                <span className="ml-auto rounded-md bg-zinc-900 border border-zinc-700 px-2 py-0.5 font-mono text-[11px] text-amber-300">
                  🔊 {activeLine.sfx_cue}
                </span>
              )}
            </div>
            <p className="text-sm md:text-base text-zinc-100 leading-snug">
              {activeLine.type === "thought" ? <em className="text-zinc-300">{activeLine.text}</em> : activeLine.text}
            </p>
            <div className="h-1 w-full rounded-full bg-zinc-800 overflow-hidden">
              <div
                className="h-full rounded-full transition-all duration-150"
                style={{ width: `${Math.round(progress * 100)}%`, backgroundColor: emo.hex }}
              />
            </div>
          </div>
        ) : (
          <div className="max-w-3xl mx-auto flex items-center justify-between text-xs text-zinc-400">
            <span>
              {activeItem && !activeItem.line
                ? "Silent panel — no dialogue"
                : "Click any panel to zoom in, or press Read Aloud to auto-zoom through the page"}
            </span>
            <span className="font-mono text-zinc-500">Z: toggle zoom · Space: play</span>
          </div>
        )}
      </div>
    </div>
  );
}

function ToggleChip({ active, onClick, label }: { active: boolean; onClick: () => void; label: string }) {
  return (
    <button
      type="button"
      onClick={onClick}
      className={`rounded-md border px-2 py-1 text-[11px] font-medium transition ${
        active
          ? "border-rose-500/50 bg-rose-500/15 text-rose-200"
          : "border-zinc-800 bg-zinc-900 text-zinc-400 hover:text-zinc-200"
      }`}
    >
      {label}
    </button>
  );
}
