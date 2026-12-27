import type { Metadata } from "next";
import "./globals.css";

export const metadata: Metadata = {
  title: "Koma Voice — Emotional Manga Voice Reader",
  description:
    "Automatically detect manga panels in reading order, extract emotion-tagged dialogue with Gemini 2.5 Flash, and play expressive character-consistent voices synced to the page.",
};

export default function RootLayout({ children }: LayoutProps<"/">) {
  return (
    <html lang="en" className="dark h-full antialiased">
      <body className="min-h-full flex flex-col bg-[#09090d] text-zinc-100 selection:bg-rose-500/30 selection:text-rose-100">
        {children}
      </body>
    </html>
  );
}
