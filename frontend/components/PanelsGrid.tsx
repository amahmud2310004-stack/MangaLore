"use client";
/* eslint-disable @next/next/no-img-element */

import { fileUrl } from "@/lib/api";
import type { PageDoc } from "@/lib/types";

interface Props {
  page: PageDoc;
  activePanelIndex: number;
  onSelectPanel: (panelIndex: number) => void;
}

export function PanelsGrid({ page, activePanelIndex, onSelectPanel }: Props) {
  return (
    <div className="flex-1 overflow-y-auto p-3 space-y-3">
      <div className="flex items-center justify-between text-xs text-zinc-400 px-1">
        <span>
          {page.panels.length} detected panels ({page.detector})
        </span>
        <span className="font-mono uppercase">{page.reading_direction} order · 3% pad</span>
      </div>

      <div className="grid grid-cols-2 gap-2.5">
        {page.panels.map((p) => {
          const active = p.index === activePanelIndex;
          return (
            <button
              key={p.index}
              type="button"
              onClick={() => onSelectPanel(p.index)}
              className={`group text-left rounded-xl border overflow-hidden transition bg-zinc-950 ${
                active
                  ? "border-rose-500 ring-1 ring-rose-500/50"
                  : "border-zinc-800 hover:border-zinc-600"
              }`}
            >
              <div className="relative aspect-[4/3] bg-zinc-900 flex items-center justify-center overflow-hidden">
                <img
                  src={fileUrl(p.crop_url)}
                  alt={`Panel ${p.index + 1}`}
                  className="w-full h-full object-contain bg-white"
                />
                {p.side !== "single" && (
                  <span className="absolute top-1.5 right-1.5 rounded-md bg-black/80 px-1.5 py-0.5 text-[10px] font-mono uppercase text-violet-300">
                    {p.side}
                  </span>
                )}
              </div>
              <div className="p-2 space-y-0.5 font-mono text-[10px] text-zinc-400">
                <div className={`font-semibold ${active ? "text-rose-300" : "text-zinc-200"}`}>
                  Panel {p.index + 1}
                </div>
                <div className="truncate">
                  px: [{p.bbox_px.join(", ")}]
                </div>
                <div className="truncate text-zinc-500">
                  norm: [{p.bbox.map((v) => v.toFixed(2)).join(", ")}]
                </div>
              </div>
            </button>
          );
        })}
      </div>
    </div>
  );
}
