#include "engine_server.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <chrono>
#include <filesystem>
#include <iostream>
#include <string>

#include "app_host.hpp"
#include "paths.hpp"
#include "sysinfo.hpp"

namespace {

using namespace koma;

/** Per-user writable app folder: %LOCALAPPDATA%\MangaLore (never next to the exe, so Program Files installs work). */
fs::path resolve_windows_data_root() {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = GetEnvironmentVariableW(L"MANGALORE_HOME", buf, MAX_PATH * 2);
    if (n > 0 && n < MAX_PATH * 2) return fs::path(std::wstring(buf, n));
    n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH * 2);
    fs::path p = (n > 0 && n < MAX_PATH * 2) ? fs::path(std::wstring(buf, n)) / L"MangaLore" : exe_dir() / L"userdata";
    bool ascii = true;
    for (wchar_t ch : p.wstring()) {
        if (ch > 127) { ascii = false; break; }
    }
    if (!ascii && GetACP() != 65001) {
        n = GetEnvironmentVariableW(L"PUBLIC", buf, MAX_PATH * 2);
        p = fs::path(n > 0 ? std::wstring(buf, n) : std::wstring(L"C:\\Users\\Public")) / L"MangaLore";
    }
    return p;
}

}  // namespace

int main(int argc, char** argv) {
    using namespace koma;
    auto t_start = std::chrono::steady_clock::now();

    bool desktop = true;
    bool devtools = false;
    int port_override = -1;
    std::string host_override;
    std::wstring screenshot_path;

    for (int i = 1; i < argc; ++i) {
        std::string a = argv[i];
        if (a == "--headless" || a == "--server") {
            desktop = false;
        } else if (a == "--devtools") {
            devtools = true;
        } else if (a == "--port" && i + 1 < argc) {
            try { port_override = std::stoi(argv[++i]); } catch (...) {}
        } else if (a == "--host" && i + 1 < argc) {
            host_override = argv[++i];
        } else if (a == "--screenshot" && i + 1 < argc) {
            screenshot_path = utf8_to_wide(argv[++i]);
        }
    }

    if (desktop && screenshot_path.empty() && activate_existing_instance()) {
        return 0;
    }

    EngineConfig cfg = build_default_engine_config(resolve_windows_data_root(), /*require_token=*/desktop, /*is_mobile=*/false);
    if (!host_override.empty()) cfg.host = host_override;
    if (port_override > 0) cfg.port = port_override;
    if (desktop) cfg.port = 0;

    EngineServer engine;
    if (!engine.start(cfg)) {
        if (desktop) {
            MessageBoxW(nullptr, L"Could not initialize MangaLore's internal audio/vision engine.", L"MangaLore",
                        MB_OK | MB_ICONERROR);
        } else {
            std::cerr << "Failed to bind http://" << cfg.host << ":" << cfg.port << "\n";
        }
        return 1;
    }

    const SysInfo& hw = sysinfo();
    if (desktop) {
        HostOptions hopt;
        hopt.url = engine.launch_url();
        hopt.title = L"MangaLore — Emotional Manga Voice Reader";
        hopt.data_root = cfg.data_root.wstring();
        hopt.low_end = (hw.tier == PerfTier::Low);
        hopt.devtools = devtools;
        hopt.screenshot_path = screenshot_path;

        int exit_code = run_desktop_host(hopt);
        engine.stop();
        return exit_code;
    }

    auto boot_ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t_start).count();
    std::cout << "==========================================================\n"
              << "  MangaLore - Native C++20 Engine (Headless Mode)\n"
              << "  URL:  " << engine.base_url() << "\n"
              << "  Boot: " << boot_ms << " ms\n"
              << "  HW:   " << hw.logical_cores << " cores, " << (hw.ram_mb / 1024) << " GB (" << hw.tier_name() << ")\n"
              << "==========================================================\n"
              << std::flush;

    engine.wait();
    return 0;
}
