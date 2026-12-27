import type {
  BookOpenResult,
  Cast,
  Health,
  PageDoc,
  PanelScript,
  ReadingDirection,
  ScriptLine,
  VoiceInfo,
} from "./types";

export const API_BASE = (process.env.NEXT_PUBLIC_API_BASE_URL || "http://localhost:8000").replace(/\/$/, "");

export const fileUrl = (path: string) => (path.startsWith("http") ? path : `${API_BASE}${path}`);

async function json<T>(res: Response): Promise<T> {
  if (!res.ok) {
    let detail = res.statusText;
    try {
      const body = await res.json();
      detail = body.detail ?? JSON.stringify(body);
    } catch {
      /* ignore */
    }
    throw new Error(`${res.status}: ${detail}`);
  }
  return res.json() as Promise<T>;
}

export const getHealth = () => fetch(`${API_BASE}/api/health`).then((r) => json<Health>(r));
export const getVoices = () => fetch(`${API_BASE}/api/voices`).then((r) => json<VoiceInfo[]>(r));
export const getCast = (seriesId: string) =>
  fetch(`${API_BASE}/api/series/${seriesId}/cast`).then((r) => json<Cast>(r));

export function isBookFile(file: File): boolean {
  const name = file.name.toLowerCase();
  return (
    name.endsWith(".pdf") ||
    name.endsWith(".cbz") ||
    file.type === "application/pdf" ||
    file.type === "application/x-cbz" ||
    file.type === "application/vnd.comicbook+zip"
  );
}

export async function uploadPage(file: File, direction: ReadingDirection, seriesId: string): Promise<PageDoc> {
  const fd = new FormData();
  fd.append("file", file);
  fd.append("reading_direction", direction);
  fd.append("series_id", seriesId);
  return json<PageDoc>(await fetch(`${API_BASE}/api/pages`, { method: "POST", body: fd }));
}

export async function uploadBook(
  file: File,
  direction: ReadingDirection,
  seriesId: string,
): Promise<BookOpenResult> {
  const fd = new FormData();
  fd.append("file", file);
  fd.append("reading_direction", direction);
  fd.append("series_id", seriesId);
  return json<BookOpenResult>(await fetch(`${API_BASE}/api/books`, { method: "POST", body: fd }));
}

export async function openBookPage(
  bookId: string,
  pageIndex: number,
  direction?: ReadingDirection,
): Promise<BookOpenResult> {
  const fd = new FormData();
  if (direction) fd.append("reading_direction", direction);
  return json<BookOpenResult>(
    await fetch(`${API_BASE}/api/books/${bookId}/pages/${pageIndex}`, { method: "POST", body: fd }),
  );
}

export async function loadSamplePage(
  kind: "single" | "spread",
  direction: ReadingDirection,
  seriesId: string,
): Promise<PageDoc> {
  const fd = new FormData();
  fd.append("kind", kind);
  fd.append("reading_direction", direction);
  fd.append("series_id", seriesId);
  return json<PageDoc>(await fetch(`${API_BASE}/api/pages/sample`, { method: "POST", body: fd }));
}

export async function redetectPage(pageId: string, direction: ReadingDirection): Promise<PageDoc> {
  const fd = new FormData();
  fd.append("reading_direction", direction);
  return json<PageDoc>(await fetch(`${API_BASE}/api/pages/${pageId}/redetect`, { method: "POST", body: fd }));
}

export async function setVoice(seriesId: string, name: string, voiceId: string): Promise<Cast> {
  return json<Cast>(
    await fetch(`${API_BASE}/api/series/${seriesId}/cast/${encodeURIComponent(name)}/voice`, {
      method: "PUT",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify({ voice_id: voiceId }),
    }),
  );
}

export async function resetCast(seriesId: string) {
  await fetch(`${API_BASE}/api/series/${seriesId}/cast`, { method: "DELETE" });
}

export async function editLine(
  pageId: string,
  panel: number,
  line: number,
  patch: Partial<Pick<ScriptLine, "text" | "emotion" | "intensity" | "delivery" | "speaker">>,
): Promise<PageDoc> {
  return json<PageDoc>(
    await fetch(`${API_BASE}/api/pages/${pageId}/panels/${panel}/lines/${line}`, {
      method: "PATCH",
      headers: { "Content-Type": "application/json" },
      body: JSON.stringify(patch),
    }),
  );
}

/** Cache-busted URL so edited lines / re-cast voices fetch fresh audio. */
export function audioUrl(pageId: string, panel: number, line: number, l: ScriptLine, voiceId: string) {
  const v = hash(`${voiceId}|${l.speaker}|${l.text}|${l.emotion}|${l.intensity}|${l.delivery}|${l.type}`);
  return `${API_BASE}/api/pages/${pageId}/audio/${panel}/${line}?v=${v}`;
}

export const voicePreviewUrl = (voiceId: string) =>
  `${API_BASE}/api/voices/${encodeURIComponent(voiceId)}/preview`;

function hash(s: string) {
  let h = 2166136261;
  for (let i = 0; i < s.length; i++) {
    h ^= s.charCodeAt(i);
    h = Math.imul(h, 16777619);
  }
  return (h >>> 0).toString(36);
}

export interface ScriptStreamHandlers {
  onStart?: (d: { panels: number; vlm_mode: string; cast: Cast }) => void;
  onPanel?: (d: { script: PanelScript; new_cast: string[]; cast: Cast; error: string | null }) => void;
  onDone?: (d: { page: PageDoc; errors: number }) => void;
  onError?: (message: string) => void;
}

/** POST + Server-Sent Events reader (EventSource can't POST). */
export async function streamScript(pageId: string, h: ScriptStreamHandlers, signal?: AbortSignal) {
  const res = await fetch(`${API_BASE}/api/pages/${pageId}/script`, { method: "POST", signal });
  if (!res.ok || !res.body) {
    h.onError?.(`${res.status}: ${await res.text()}`);
    return;
  }
  const reader = res.body.getReader();
  const decoder = new TextDecoder();
  let buf = "";
  for (;;) {
    const { value, done } = await reader.read();
    if (done) break;
    buf += decoder.decode(value, { stream: true }).replace(/\r\n/g, "\n");
    let sep: number;
    while ((sep = buf.indexOf("\n\n")) !== -1) {
      const chunk = buf.slice(0, sep);
      buf = buf.slice(sep + 2);
      let event = "message";
      const data: string[] = [];
      for (const ln of chunk.split("\n")) {
        if (ln.startsWith("event:")) event = ln.slice(6).trim();
        else if (ln.startsWith("data:")) data.push(ln.slice(5).trimStart());
      }
      if (!data.length) continue;
      const payload = JSON.parse(data.join("\n"));
      if (event === "start") h.onStart?.(payload);
      else if (event === "panel") h.onPanel?.(payload);
      else if (event === "done") h.onDone?.(payload);
      else if (event === "error") h.onError?.(payload.message);
    }
  }
}
