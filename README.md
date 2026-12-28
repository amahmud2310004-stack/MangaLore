<div align="center">
  <img src="docs/screenshots/logo.png" alt="MangaLore Emblem" width="96" height="96" />

  <h1>MANGALORE</h1>
  <p><strong>Emotional Manga Voice Reader — Standalone Native C++20 App for Windows, Android &amp; macOS (Coming Soon)</strong></p>

  <p>
    <a href="https://github.com/amahmud2310004-stack/MangaLore/releases/download/v2.0.0/MangaLore-Setup-v2.0.0.exe">
      <img src="https://img.shields.io/badge/Download-MangaLore--Setup--v2.0.0.exe-C81038?style=for-the-badge&logo=windows&logoColor=white" alt="Download Windows Installer" />
    </a>
    <a href="https://github.com/amahmud2310004-stack/MangaLore/releases/download/v2.0.0/MangaLore-Android-v2.0.0.apk">
      <img src="https://img.shields.io/badge/Download-MangaLore--Android--v2.0.0.apk%20(31%20MB)-3DDC84?style=for-the-badge&logo=android&logoColor=090D16" alt="Download Android APK" />
    </a>
    <img src="https://img.shields.io/badge/Platform-Windows%2010%20%2F%2011%20(x64)-12182B?style=for-the-badge&logo=windows&logoColor=5EEAD4" alt="Windows x64" />
    <img src="https://img.shields.io/badge/Platform-Android%208.0%2B%20(ARM64%20%2F%20ARMv7)-12182B?style=for-the-badge&logo=android&logoColor=3DDC84" alt="Android 8.0+" />
    <img src="https://img.shields.io/badge/macOS-Coming%20Soon-2E3A59?style=for-the-badge&logo=apple&logoColor=white" alt="macOS Coming Soon" />
    <img src="https://img.shields.io/badge/C%2B%2B20-Native%20WIN32%20%2F%20NDK-1B233D?style=for-the-badge&logo=cplusplus&logoColor=white" alt="C++20" />
    <img src="https://img.shields.io/badge/AI%20Engine-ONNX%20Runtime%20(100%25%20Local)-FDE047?style=for-the-badge&logo=onnx&logoColor=090D16" alt="ONNX Runtime" />
    <img src="https://img.shields.io/badge/License-MIT-FF8A9B?style=for-the-badge" alt="MIT License" />
  </p>

  <p>
    Turn any manga page, <code>.CBZ</code> archive, multi-page <code>.PDF</code>, or live browser manga tab into a
    <strong>synced, character-consistent anime audio drama</strong> — completely offline, with automatic panel detection,
    emotion-tagged dialogue, Japanese &amp; written SFX separation, adaptive OST ambience, and local neural anime-dub voices.
  </p>

  <p>
    <a href="https://github.com/amahmud2310004-stack/MangaLore/releases/download/v2.0.0/MangaLore-Setup-v2.0.0.exe"><strong>⬇ Download Windows Installer (242 MB)</strong></a>
    &nbsp;&nbsp;·&nbsp;&nbsp;
    <a href="https://github.com/amahmud2310004-stack/MangaLore/releases/download/v2.0.0/MangaLore-Android-v2.0.0.apk"><strong>⬇ Download Android APK (31.1 MB)</strong></a>
    &nbsp;&nbsp;·&nbsp;&nbsp;
    <strong>🍎 macOS (Coming Soon)</strong>
  </p>

  <br />
  <img src="docs/screenshots/mangalore-reader.png" alt="MangaLore Active Reader Showcase" width="100%" />
</div>

---

## Table of Contents

- [Download & Install (Windows, Android & macOS)](#download--install-windows-android--macos)
- [Android App (Kotlin + Native C++20 NDK Engine)](#android-app-kotlin--native-c20-ndk-engine)
- [Showcase](#showcase)
- [Why MangaLore?](#why-mangalore)
- [Built for Every PC Worldwide (Hardware Auto-Scaling)](#built-for-every-pc-worldwide-hardware-auto-scaling)
- [Architecture & End-to-End Pipeline](#architecture--end-to-end-pipeline)
- [Measured Performance](#measured-performance)
- [User Guide](#user-guide)
  - [Reading Local Pages, CBZ & PDF Chapters](#1-reading-local-pages-cbz--pdf-chapters)
  - [Listening Live from Any Manga Website (No Downloads)](#2-listening-live-from-any-manga-website-no-downloads)
  - [Collections, Saved Progress & Automatic Cache Cleanup](#3-collections-saved-progress--automatic-cache-cleanup)
  - [Playback Modes, Voices, SFX & Ambience](#4-playback-modes-voices-sfx--ambience)
  - [Keyboard Shortcuts](#keyboard-shortcuts)
- [Build & Package From Source (Windows)](#build--package-from-source-windows)
- [Optional: Enable Gemini 2.5 Flash VLM & Expressive TTS](#optional-enable-gemini-25-flash-vlm--expressive-tts)
- [Legacy Web Prototype (FastAPI + Next.js)](#legacy-web-prototype-fastapi--nextjs)
- [Project Structure](#project-structure)
- [Troubleshooting & FAQ](#troubleshooting--faq)
- [License](#license)

---

## Download & Install (Windows, Android & macOS)

Download prebuilt releases directly from **[GitHub Releases](https://github.com/amahmud2310004-stack/MangaLore/releases/latest)** — no Python, Node.js, or internet connection required after install:

| Platform | Asset | Size | Status & Notes |
| --- | --- | --- | --- |
| **Windows 10 / 11 (x64)** | **[`MangaLore-Setup-v2.0.0.exe`](https://github.com/amahmud2310004-stack/MangaLore/releases/download/v2.0.0/MangaLore-Setup-v2.0.0.exe)** | `242 MB` | **Available** — Complete offline installer (C++20 desktop app + PP-OCRv5 + WD-ViT-Tagger-v3 INT8 + Kokoro-82M INT8 + PDFium + eSpeak-NG + offline fonts) |
| **Android 8.0+ (ARM64 + ARMv7)** | **[`MangaLore-Android-v2.0.0.apk`](https://github.com/amahmud2310004-stack/MangaLore/releases/download/v2.0.0/MangaLore-Android-v2.0.0.apk)** | `31.1 MB` | **Available** — Standalone native NDK C++20 app with bundled PP-OCRv5 Mobile + Android Offline TTS + Built-in Manga Web Browser + In-App Model Manager (Kokoro-82M / WD-ViT / JP SFX) |
| **macOS (Apple Silicon & Intel)** | *Native `.dmg` installer* | — | **Coming Soon** — Native C++20 engine + `WKWebView` macOS desktop app on the roadmap |

### Windows Install
1. Run **`MangaLore-Setup-v2.0.0.exe`** (installs for your user in `%LOCALAPPDATA%\Programs\MangaLore` with **no admin prompt** required, or choose *Install for all users* if preferred).
2. Optionally check **Create a desktop shortcut** and click **Finish** to launch **MangaLore** straight from the Start Menu or Desktop.
3. Uninstall cleanly anytime from **Windows Settings → Installed Apps → MangaLore** (your Collections & saved reading progress in `%LOCALAPPDATA%\MangaLore` stay preserved).

### Android Install
1. Download **[`MangaLore-Android-v2.0.0.apk`](https://github.com/amahmud2310004-stack/MangaLore/releases/download/v2.0.0/MangaLore-Android-v2.0.0.apk)** onto your Android 8.0+ phone or tablet.
2. Tap the APK to install (allow *Install unknown apps* if prompted).
3. Open **MangaLore** — English PP-OCRv5 + Android Offline TTS work immediately; open **Studio → AI Models** anytime to download **Kokoro-82M Anime Voices**, **Japanese Katakana SFX**, or **WD-ViT-Tagger-v3**.

- **SHA-256 (`MangaLore-Setup-v2.0.0.exe`):** `B6ABEC75CE9260EF400FD2F1EB87A8ECA9FF32CF711847492D18586A81223C44`
- **SHA-256 (`MangaLore-Android-v2.0.0.apk`):** `A42F09007F9CFF865E8C7DB93BB0C823E3F752B7EF14EB0DCD1264927351A593`
- **Windows SmartScreen note:** Because this open-source release is unsigned, Windows Defender SmartScreen may show *"Windows protected your PC"* on first run — click **More info → Run anyway** (or verify the SHA-256 above / build from source below).

---

## Android App (Kotlin + Native C++20 NDK Engine)

MangaLore now runs **100% standalone offline on Android 8.0+ (`arm64-v8a` & `armeabi-v7a`)** by compiling the exact same C++20 engine (`cpp/src/`) natively via Android NDK alongside a mobile-first Kotlin host and Studio UI (`android/`):

- **Lightweight ~31 MB APK (Works Out of the Box):** Bundles **PP-OCRv5 Mobile** (`12.6 MB`), the 60,000-word Kokoro IPA lexicon + G2P engine, 126k-word OCR repair lexicon, native `libwebp` + `stb_image` + `miniz` CBZ + Android `PdfRenderer` PDF engine, and built-in **Android Offline TextToSpeech** routed directly through the Studio Web Audio Engine (hall reverb, 14 anime SFX cues, and 7-scene auto-ducking OST ambience).
- **In-App AI Model Manager (`Studio → AI Models`):** Download optional packs on demand with live progress — or import local `.onnx`/`.bin`/`.csv` files copied from your PC — with zero app restart:
  - **Kokoro-82M Anime Dub Voices (`115 MB`)** — upgrades voices to all 30 blended neural anime-dub voices offline.
  - **Japanese Katakana SFX OCR (`81 MB`)** — detects Japanese Katakana/Hiragana SFX and maps them to sound cues.
  - **WD-ViT-Tagger-v3 Gender & Scene (`361 MB` / `93 MB INT8 import`)** — visual male/female/age voice casting & scene ambience.
- **Built-in Manga Web Browser (`Web` tab):** Browse and log into MangaDex, MANGA Plus, WEBTOON, VIZ, or any manga site inside the app and tap **Capture & Voice** to read pages aloud with zero downloads, or stream MangaDex chapter URLs directly in memory.
- **Background Audio Drama & File Integration:** Runs a Foreground Media Playback Service with lock-screen / notification **Play/Pause, Prev, Next** controls, touch swipe page turns (RTL/LTR aware), in-app **Gemini API Key** settings, and **Open with MangaLore** support for `.cbz`, `.pdf`, and images from Android Files.

### Build the Android APK From Source

```powershell
# PowerShell (uses local JDK 17 + Android SDK/NDK 26 + Gradle 8.7 wrapper)
powershell -ExecutionPolicy Bypass -File android\build_apk.ps1 -Variant release
# Output: dist\MangaLore-Android-v2.0.0.apk (~31 MB, signed & ready to install)
```

Or open `android/` in **Android Studio**, or trigger the included GitHub Actions workflow ([`.github/workflows/android-build.yml`](.github/workflows/android-build.yml)) to build and upload the APK automatically in CI.

---

## Showcase

### 1. Active Panel Spotlight, Emotion Script & Non-Spoken SFX Separation
Panels are detected in true reading order (`RTL` for manga / `LTR` for comics) with clean artwork (no numbers overlaid unless **Debug #s** is toggled). Written and Japanese Katakana SFX (like `CREEEAK... → door_creak` or `ドゴォン → explosion`) are separated into interactive sound cues instead of being read aloud as awkward speech.

![Active Reader View](docs/screenshots/mangalore-reader.png)

### 2. Collections, Persistent Progress & Automatic Phase Cleanup
Organize unlimited chapters under named series collections with a shared character voice cast. MangaLore saves exact **page, panel, and line** progress across restarts, pre-parses upcoming pages in the background while open, and automatically deletes parsed page caches (`🧹 Freed`) as soon as a chapter finishes.

![Collections & Saved Progress](docs/screenshots/mangalore-collections.png)

### 3. Listen Live From Any Browser Window or URL — Zero Downloads
Select any open Chrome, Edge, or Firefox manga window (MangaPlus, VIZ, MangaDex, Webtoon, etc.) via native Win32 window capture with automatic browser address-bar trimming and hands-free **Auto-Read on Page Turn**, or stream a MangaDex / web chapter URL directly in memory.

![Listen from Browser Tab & Web Stream](docs/screenshots/mangalore-tab-web.png)

### 4. Standalone Native Desktop Studio (100% Offline UI)
Launches directly in its own native Windows GUI window (`MangaLore.exe`) with custom app icon, dark Windows 10/11 title bar, Per-Monitor V2 DPI scaling, and precompiled offline fonts & Tailwind CSS (zero CDN calls, zero browser tabs, zero console popup).

![Desktop App Launch Screen](docs/screenshots/mangalore-home.png)

---

## Why MangaLore?

| Capability | How MangaLore Implements It |
| --- | --- |
| **True PC Desktop App** | Native `WIN32` C++20 executable (`MangaLore.exe`) hosting an embedded WebView2 view over a private ephemeral loopback bridge locked by a per-launch **192-bit random secret token** (`BCryptGenRandom`). No browser tab, no fixed open port, no console flash. |
| **Zero-OpenCV Native Panel Detector** | Pure C++20 `O(W·H)` integral-image adaptive thresholding, separable morphological closing, Union-Find blobs, narrow 3–4 px gutter splitting, double-page spread detection (`width / height > 1.15`), Recursive XY-Cut with slanted-border tolerance, and 3%-padded JPEG crops. |
| **99.9%+ Accurate Local Manga OCR** | Native C++ ONNX Runtime C-API running **PP-OCRv5** (`ch_PP-OCRv5_det_mobile` + `en_PP-OCRv5_rec_mobile` + lazy multilingual `ch_PP-OCRv5_rec_server` for Japanese Katakana/Hiragana SFX), rotating-calipers min-area boxes, analytical unclip, bilinear quad deskew, 126k-word DP fused-word & hyphen repair, and speech-bubble clustering. |
| **Visual Gender & Scene Matching** | Local **WD-ViT-Tagger-v3 INT8** ONNX classifier matches male vs. female voices and character age directly to the artwork drawn in each panel, preserves single-speaker voice consistency across multi-bubble panels, and detects 7 scene ambiences + visual action SFX. |
| **Anime-Dub Local Neural Voices** | Native C++ **Kokoro-82M v1.0 INT8** ONNX + dynamic `espeak-ng.dll` IPA phonemizer + blended 30-voice anime catalog (`voices-v1.0.bin`) + anime/manga phonetic pronunciation dictionary (`ki → kee`, `Asta → Ahsta`, `Yuno → Yoono`, `mana → mahna`, `Zetten → Zet-ten`, etc.). |
| **Studio Web Audio Engine** | 14-cue procedural anime SFX routed through stereo hall convolution reverb & warm soft-clip limiting, 7-scene auto-ducking OST background ambience (ducks to 42% while characters speak), and silence-trimmed `<15 ms` `AudioBuffer` turn transitions. |
| **Universal Format Support** | `.cbz` (native `miniz` with natural numeric sort), multi-page `.pdf` (dynamically loaded `pdfium.dll`), `.png` / `.jpg` (Windows WIC), and `.webp` via **built-in static `libwebp`** (works even on PCs without the Microsoft Store WebP codec). |
| **Full-Page & Auto-Zoom Preference** | Persistent user toggle between **Full Page** (spotlight dimming + on-demand `Z` / double-click peek zoom) and **Auto-Zoom** (smooth GPU `translate3d + scale` panel camera tracking). |

---

## Built for Every PC Worldwide (Hardware Auto-Scaling)

MangaLore is compiled with universal baseline **`-march=x86-64 -mtune=generic`** and **100% static GCC/C++/pthread/libwebp linking** — its PE import table references **only** built-in Windows OS DLLs (no Visual C++ Redistributable, no MinGW DLLs, no Python, no Node.js).

At startup, [`cpp/src/sysinfo.hpp`](cpp/src/sysinfo.hpp) inspects the host PC's logical cores and physical RAM and automatically tunes every subsystem:

| Auto-Detected Tier | Hardware Profile | ONNX Threads | OCR Det Cap | Model Warmup | Advance Pre-Parse Window | Chromium View Flags |
| --- | --- | --- | --- | --- | --- | --- |
| **`low`** (Potato PC) | `< 6 GB` RAM or `≤ 2` cores | `1–2` threads | `1440 px` (`~2×` faster, `45%` less peak RAM) | Lazy on first use (minimal idle RAM) | `2` pages ahead (sliding window) | `--enable-low-end-device-mode --renderer-process-limit=2` |
| **`balanced`** | `6–12 GB` RAM or `3–4` cores | `75%` of cores | `1900 px` (`1.6×`) | Background warmup after window opens | `5` pages ahead | Standard hardware-accelerated |
| **`high`** | `12+ GB` RAM & `5+` cores | Up to `6` threads | `1900 px` (`1.6×`) | Background warmup after window opens | **Full chapter** in advance | Standard hardware-accelerated |

- **Arena Memory Control:** Persistent ONNX CPU memory arenas are disabled on large vision/OCR graphs (`DisableCpuMemArena`), returning peak activation buffers immediately to Windows instead of hoarding gigabytes of RAM, while kept enabled on Kokoro's tiny TTS graph for `~2×` faster speech synthesis.
- **Safe User Data Path:** Collections, reading progress, and voice casts live in `%LOCALAPPDATA%\MangaLore` (with automatic ASCII fallback for older Windows 10 systems with non-ASCII user profiles), so the app works even when installed in read-only `Program Files`.

---

## Architecture & End-to-End Pipeline

```mermaid
flowchart TB
    subgraph Window["Native Windows Desktop App (MangaLore.exe · WIN32 GUI)"]
        WV["Embedded WebView2 View<br/>Offline Tailwind CSS + Local WOFF2 Fonts<br/>Web Audio Reverb SFX · Auto-Ducking OST · AudioBuffer Player"]
        WC["Win32 Native Window Capture<br/>PrintWindow + BitBlt + Auto Browser Chrome Crop"]
    end

    subgraph IPC["Private Ephemeral Loopback IPC (127.0.0.1:random · 192-bit Token Cookie)"]
        API["Multithreaded C++20 Engine (cpp-httplib)"]
        PRE["Low-Priority PreparseManager<br/>Background Advance Parser + Auto Chapter Cleanup"]
    end

    subgraph AI["100% Local C++20 Vision, OCR & Neural TTS Stack"]
        DEC["Image & Archive Layer<br/>Static libwebp · WIC · miniz CBZ · PDFium PDF"]
        PAN["Pure C++20 Panel Detector<br/>Integral Threshold · Gutter Split · XY-Cut RTL/LTR"]
        OCR["PP-OCRv5 ONNX<br/>DBNet + EN Rec + Japanese Katakana SFX"]
        VIS["WD-ViT-Tagger-v3 INT8<br/>Visual Gender · Age · Scene Ambience · Action SFX"]
        TTS["Kokoro-82M INT8 + eSpeak-NG<br/>Anime Pronunciation Polish · 24 kHz WAV Cache"]
        GEM["Optional WinHTTP Gemini 2.5 Flash<br/>(Active only if GEMINI_API_KEY is set)"]
    end

    subgraph Disk["%LOCALAPPDATA%\\MangaLore"]
        DB["collections/*.json · casts/*.json · window.txt<br/>Temporary page phases (auto-deleted on chapter finish)"]
    end

    WV <-->|"Authenticated JSON / SSE / WAV"| API
    WC --> API
    API --> DEC --> PAN
    PAN --> OCR
    PAN --> VIS
    OCR --> TTS
    VIS --> TTS
    PAN -.->|"Optional Cloud Mode"| GEM
    API <--> PRE
    API <--> DB
    PRE <--> DB
```

---

## Measured Performance

Benchmarked on `MangaLore.exe` (C++20 Release `-O3`) against a real 19-page WebP manga chapter (`.cbz`) and multi-page `.pdf`:

| Metric | Measured Result |
| --- | --- |
| **Executable cold boot (to live window IPC)** | **`11–15 ms`** (`~9 MB` initial process RAM) |
| **All local ONNX models warm (OCR + Vision + Kokoro)** | **`1.20 s`** (`~282 MB` working set) |
| **Full-load working-set RAM** (CBZ + PDF + OCR + Vision + Kokoro) | **`~390–506 MB`** (zero Python, zero Node.js, zero OpenCV) |
| **19-page WebP CBZ open + Page 1 panel detection** | **`~218 ms`** (`~49–58 ms` on simple pages) |
| **Multi-page PDF render + 6-panel detection (PDFium)** | **`~340 ms`** |
| **Pre-parsed page turn (SSE hit from `PreparseManager`)** | **`16.1 ms`** (instant, zero re-OCR) |
| **Kokoro-82M C++ anime-dub WAV synthesis** | **`~685–715 ms`** per ~4 s 24 kHz WAV (**`2.1 ms`** cached) |
| **Clean Windows `PATH` portability check** | Verified launching with `PATH=C:\Windows\System32;C:\Windows` and isolated `MANGALORE_HOME` |

---

## User Guide

### 1. Reading Local Pages, CBZ & PDF Chapters
1. Double-click **`MangaLore.exe`** (inside `dist\MangaLore\`) or **`Launch_MangaLore.bat`**.
2. Click **Open File** (or drag and drop any `.png`, `.jpg`, `.webp`, `.cbz`, or `.pdf` onto the canvas).
3. Choose reading direction in the top bar: **RTL ◀** (Japanese manga, default) or **LTR ▶** (Western comics / manhwa).
4. Press **`Space`** (or click the crimson **Play** button) to start voiced playback with synced panel focus, anime SFX, and background ambience.

### 2. Listening Live from Any Manga Website (No Downloads)
1. Open your favorite manga site in Chrome, Edge, or Firefox (e.g., MangaPlus, VIZ, MangaDex, Webtoon).
2. In MangaLore, click **Listen from Tab** (or open the **Tab/Web** inspector tab).
3. **Option A — Live Browser Window Capture (works on 100% of sites, even behind logins):**
   - Pick your open browser window from the dropdown (click **↻** to refresh) and click **Connect & Read**.
   - MangaLore automatically trims the browser tab/address bar, detects panels, transcribes, and reads aloud.
   - Leave **Auto-Read on Page Turn: ON** to turn pages in your browser and have MangaLore automatically read each new page hands-free (or press **`C`** to capture manually).
4. **Option B — Stream by URL (in-memory, zero downloaded archives):**
   - Paste a MangaDex chapter link (`https://mangadex.org/chapter/<uuid>`) or direct manga webpage URL, optionally pick a Collection, and click **Stream**.

### 3. Collections, Saved Progress & Automatic Cache Cleanup
1. Open the **Library** tab, enter a series title (e.g., *Black Clover*), and click **+ Create**.
2. Click **+ Add Chapters** to add one or dozens of `.cbz` / `.pdf` files at once (naturally sorted in chapter order), or click **+ Add Current** to file the chapter you are reading.
3. Click **▶ Start** / **▶ Resume p.X** anytime — even after closing and reopening MangaLore, playback resumes at the exact saved **page, panel, and line** under the collection's shared voice cast.
4. While open, the top bar displays **`⚡ Pre-parsing X/N`** as the background worker parses remaining pages in advance. When you finish the last page (or click **Finish & Free Cache**), all parsed page JPEGs, panel crops, scripts, and cached WAV files for that chapter are **automatically deleted** while your progress & source archive remain safe.

### 4. Playback Modes, Voices, SFX & Ambience
- **View Mode:** Switch anytime between **Full Page** and **Auto-Zoom** in the viewer toolbar (your choice is saved automatically). Press **`Z`** or double-click any panel to peek-zoom on demand.
- **Voice Casting:** Open the **Cast** tab to reassign any speaker across 30 Male/Female anime-dub voices and click **▶ Test** to audition a live Kokoro neural sample. Overrides lock and persist across every chapter in the series.
- **Script Editing & Export:** Click the pencil icon (`✎`) on any line in the **Script** tab to edit text, speaker, emotion, or intensity; click **JSON** to export the full structured script.
- **Audio Controls:** Adjust playback speed (`0.85x–1.5x`), toggle **SFX** and **BG** ambience independently, dial the ambience volume slider, or switch between **Dub** (local Kokoro/Gemini neural TTS) and **Web** (system Web Speech fallback).

### Keyboard Shortcuts

| Shortcut | Action |
| --- | --- |
| `Space` | Play / Pause voice reader |
| `Z` | Toggle panel zoom peek / full page |
| `←` / `→` | Previous / Next spoken line |
| `Shift + ←` / `Shift + →` | Previous / Next panel |
| `[` / `]` | Previous / Next page (in CBZ / PDF / Web chapters) |
| `C` | Capture & read active browser window now (when connected in Tab/Web mode) |
| Double-click panel | Focus & zoom directly into that panel |

---

## Build & Package From Source (Windows)

### Prerequisites
- **Windows 10 or 11 (x64)**
- **MinGW-w64 (WinLibs GCC 13+ UCRT)** or **MSVC**, **CMake 3.20+**, and **Ninja**
- Local ONNX models (for 100% offline OCR + Vision + Kokoro anime-dub TTS):
  - **PP-OCRv5:** `ch_PP-OCRv5_det_mobile.onnx`, `en_PP-OCRv5_rec_mobile.onnx`, and optional `ch_PP-OCRv5_rec_server.onnx` (available via `rapidocr` / PaddleOCR)
  - **WD-ViT-Tagger-v3 INT8:** `model.int8.onnx` + `selected_tags.csv` (from `SmilingWolf/wd-vit-tagger-v3`, dynamically quantized to INT8 via ONNX Runtime)
  - **Kokoro-82M v1.0 INT8:** `kokoro-v1.0.int8.onnx` + `voices-v1.0.bin` (from `thewh1teagle/kokoro-onnx`)
  - Runtime DLLs: `onnxruntime.dll` (v1.20+), `espeak-ng.dll` + `espeak-ng-data/` (from `espeakng-loader`)

> **Tip:** If you set up `/backend/.venv` once (`pip install -r backend/requirements.txt`), CMake and `cpp/package_portable.ps1` automatically locate and bundle `onnxruntime.dll`, `espeak-ng.dll`, and the ONNX models from `backend/`!

### Build Commands (PowerShell)

```powershell
# 1. Configure & compile the universal x86-64 WIN32 release binary
cmake -S cpp -B cpp/build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build cpp/build

# 2. Package a 100% self-contained portable Windows folder into dist\MangaLore\
powershell -ExecutionPolicy Bypass -File cpp\package_portable.ps1

# 3. Launch the standalone desktop app
.\dist\MangaLore\MangaLore.exe

# 4. (Optional) Compile the standalone Windows Installer (.exe) via Inno Setup 6
ISCC.exe cpp\installer\MangaLore.iss
# Output: dist\MangaLore-Setup-v2.0.0.exe
```

### Developer CLI Flags (`MangaLore.exe`)
- *(no flags)* — Normal native desktop GUI mode (single-instance, token-protected ephemeral IPC).
- `--devtools` — Enables DevTools (`F12`) and context menus inside the desktop window.
- `--headless --port 8080` — Runs the C++ engine headlessly on a fixed port for automated testing.
- `--screenshot output.png` — Launches the native window, captures a rendered PNG screenshot, and exits cleanly.

---

## Optional: Enable Gemini 2.5 Flash VLM & Expressive TTS

MangaLore runs **100% offline out of the box**, and also includes a native WinHTTP TLS client ([`cpp/src/gemini_client.cpp`](cpp/src/gemini_client.cpp)) for cloud **Gemini 2.5 Flash** vision transcription and **Gemini Expressive TTS**.

Create `%LOCALAPPDATA%\MangaLore\.env` (or `backend/.env`):

```env
GEMINI_API_KEY=your_google_ai_studio_api_key
VLM_MODE=auto          # auto | gemini | ocr
TTS_MODE=auto          # auto | gemini | kokoro | browser
GEMINI_MODEL=gemini-2.5-flash
GEMINI_TTS_MODEL=gemini-2.5-flash-preview-tts
SCRIPT_LANGUAGE=English
```

---

## Legacy Web Prototype (FastAPI + Next.js)

The original full-stack web prototype remains preserved in `/backend` (Python FastAPI) and `/frontend` (Next.js App Router + TypeScript + Tailwind CSS):

```powershell
# Backend (http://localhost:8000)
cd backend
python -m venv .venv
.\.venv\Scripts\Activate.ps1
pip install -r requirements.txt
Copy-Item .env.example .env
uvicorn main:app --reload --port 8000

# Frontend (http://localhost:3000) in a second terminal
cd frontend
Copy-Item .env.example .env.local
npm install
npm run dev
```

Or double-click `start.bat` to launch both web servers. Run prototype verification tests with:

```powershell
cd backend; pytest -q
cd frontend; npm run lint; npm run build
```

---

## Project Structure

```text
MangaLore/
├── Launch_MangaLore.bat          # One-click launcher for dist/MangaLore/MangaLore.exe
├── start_cpp.bat                 # Auto-build & launch wrapper for native C++20 app
├── start.bat                     # Launcher for legacy Python + Next.js prototype
├── docs/screenshots/             # Live showcase screenshots & emblem
├── .github/workflows/            # CI workflow building MangaLore Android APK automatically
├── android/                      # Standalone Native Android App (Kotlin + NDK C++20)
│   ├── build_apk.ps1             # One-command release/debug APK builder -> dist/MangaLore-Android-v2.0.0.apk
│   └── app/src/main/
│       ├── cpp/                  # Android NDK CMakeLists.txt & JNI PlatformHooks bridge
│       ├── java/com/mangalore/app/ # MainActivity, NativeEngine, ModelManager, PlaybackService, WebMangaBrowserDialog, Pdf/Tts/Http bridges
│       └── assets/               # Mobile Studio UI, bundled PP-OCRv5 Mobile, 60k Kokoro IPA lexicon
├── cpp/                          # Standalone Native C++20 Desktop App & Shared Cross-Platform Core
│   ├── CMakeLists.txt            # Universal x86-64 WIN32 static build + libwebp
│   ├── package_portable.ps1      # Creates portable dist/MangaLore/ bundle
│   ├── installer/MangaLore.iss   # Inno Setup 6 script producing dist/MangaLore-Setup-v2.0.0.exe
│   ├── resources/                # App icon (app.ico), Win32 resource script & manifest
│   ├── assets/                   # OCR CTC dictionaries, 126k English lexicon, Kokoro IPA vocab & 60k IPA lexicon
│   ├── third_party/              # httplib, nlohmann/json, miniz, stb, libwebp, WebView2, PDFium, ORT header
│   ├── ui/                       # Single-file studio UI + precompiled offline Tailwind CSS & woff2 fonts
│   └── src/
│       ├── engine_server.cpp     # Cross-platform HTTP/SSE/WAV loopback engine, Collections, PreparseManager, Settings & Models API
│       ├── platform_hooks.hpp    # Platform abstraction hooks (Android HTTP/PDF/TTS/ModelManager)
│       ├── main.cpp              # Windows desktop entry & CLI flags
│       ├── app_host.cpp          # Native WIN32 window + embedded WebView2 + Edge fallback
│       ├── window_capture.cpp    # Native Win32 PrintWindow/BitBlt browser window capture
│       ├── sysinfo.hpp           # Automatic CPU/RAM tier detection & hardware scaling
│       ├── panel_detector.cpp    # Pure C++20 zero-OpenCV panel segmentation & Recursive XY-Cut
│       ├── local_ocr.cpp         # Native PP-OCRv5 DBNet + CTC + Japanese SFX + bubble clustering
│       ├── panel_vision.cpp      # Native WD-ViT-Tagger-v3 INT8 gender/emotion/scene classifier
│       ├── tts_kokoro.cpp        # Native Kokoro-82M INT8 + eSpeak-NG anime-dub TTS
│       ├── voice_casting.cpp     # 30-voice character-consistent series casting
│       ├── book_reader.cpp       # Native CBZ (miniz) + multi-page PDF (PDFium)
│       ├── web_fetcher.cpp       # Native WinHTTP MangaDex / web chapter streamer
│       ├── gemini_client.cpp     # Optional WinHTTP Gemini 2.5 Flash VLM & TTS client
│       ├── image.cpp             # Built-in static libwebp + Windows WIC + JPEG encoder
│       └── ort_runtime.cpp       # Dynamic onnxruntime.dll loader with potato-PC arena control
├── backend/                      # Original Python FastAPI backend
└── frontend/                     # Original Next.js TypeScript frontend
```

---

## Troubleshooting & FAQ

- **Why is `dist/MangaLore/` ~357 MB?**
  It bundles every offline AI model (`PP-OCRv5`, `WD-ViT-Tagger-v3 INT8`, `Kokoro-82M INT8` + 30 voice embeddings), `onnxruntime.dll`, `pdfium.dll`, `espeak-ng`, and offline fonts so the app runs on any PC with **zero downloads and zero internet**.
- **Does it work on an older Windows 10 PC without Microsoft WebView2 installed?**
  Yes. `MangaLore.exe` checks for WebView2 at launch; if missing, it runs the bundled silent `MicrosoftEdgeWebview2Setup.exe` bootstrapper once (if online) or falls back cleanly to an app-mode Edge window.
- **Why did a website fail to stream via "Stream by URL"?**
  Many manga websites render pages dynamically in JavaScript or protect image endpoints behind logins. Use **Listen from Browser / Window** directly above it — it captures from your own open browser tab with zero downloads and works on every site.
- **Where are my Collections and saved progress stored?**
  In `%LOCALAPPDATA%\MangaLore\data\`. Deleting `MangaLore` or moving the app folder to another drive will never erase your reading progress.

---

## License

Released under the [MIT License](LICENSE).
