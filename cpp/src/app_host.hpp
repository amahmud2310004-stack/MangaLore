#pragma once

#include <string>

namespace koma {

struct HostOptions {
    std::string url;               // internal engine URL loaded into the window
    std::wstring title = L"MangaLore";
    std::wstring data_root;        // %LOCALAPPDATA%\MangaLore (window placement, WebView2 profile, logs)
    bool low_end = false;          // enable Chromium low-end-device mode
    bool devtools = false;         // F12 / inspect (development only)
    std::wstring screenshot_path;  // developer self-test: save a PNG of the window then quit
};

/** Creates the main application window (embedded WebView2, with Edge --app fallback) and runs its message loop.
 *  Returns the process exit code once the window is closed.
 */
int run_desktop_host(const HostOptions& opt);

/** Returns true when another MangaLore instance already owns the window (and brings it to the front). */
bool activate_existing_instance();

}  // namespace koma
