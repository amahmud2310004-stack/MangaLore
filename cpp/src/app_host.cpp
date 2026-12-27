#include "app_host.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <shlobj.h>

#include <atomic>
#include <cstdio>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#include "../third_party/webview2/WebView2.h"
#include "paths.hpp"
#include "webview2_iids.h"

namespace koma {

namespace {

constexpr wchar_t kWndClass[] = L"MangaLoreMainWindow";
constexpr UINT WM_APP_RUNTIME_READY = WM_APP + 2;
constexpr UINT WM_APP_SHOT_DONE = WM_APP + 3;
constexpr UINT_PTR kShotTimer = 77;

// --------------------------------------------------------------------------------------
// Minimal COM callback object so we can use WebView2 from MinGW without WRL.
// --------------------------------------------------------------------------------------
template <class Iface, class... A>
struct Cb final : Iface {
    std::atomic<ULONG> rc{1};
    const GUID* iid;
    std::function<HRESULT(A...)> fn;
    Cb(const GUID& g, std::function<HRESULT(A...)> f) : iid(&g), fn(std::move(f)) {}

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID r, void** o) override {
        if (IsEqualIID(r, IID_IUnknown) || IsEqualIID(r, *iid)) {
            *o = static_cast<Iface*>(this);
            AddRef();
            return S_OK;
        }
        *o = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++rc; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --rc;
        if (!r) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE Invoke(A... a) override { return fn(a...); }
};

template <class Iface, class... A, class F>
Iface* make_cb(const GUID& g, F&& f) {
    return new Cb<Iface, A...>(g, std::function<HRESULT(A...)>(std::forward<F>(f)));
}

// --------------------------------------------------------------------------------------
// State
// --------------------------------------------------------------------------------------
HostOptions g_opt;
HINSTANCE g_inst = nullptr;
HWND g_hwnd = nullptr;
HMODULE g_loader = nullptr;
ICoreWebView2Controller* g_ctrl = nullptr;
ICoreWebView2* g_wv = nullptr;
std::wstring g_status = L"Starting MangaLore...";
bool g_ready = false;
std::wstring g_placement_file;

using CreateEnvFn = HRESULT(STDAPICALLTYPE*)(PCWSTR, PCWSTR, ICoreWebView2EnvironmentOptions*,
                                             ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler*);
using GetVerFn = HRESULT(STDAPICALLTYPE*)(PCWSTR, LPWSTR*);

void set_status(const std::wstring& s) {
    g_status = s;
    if (g_hwnd) InvalidateRect(g_hwnd, nullptr, TRUE);
}

// --------------------------------------------------------------------------------------
// Window placement persistence
// --------------------------------------------------------------------------------------
struct Placement {
    int x = CW_USEDEFAULT, y = CW_USEDEFAULT, w = 1360, h = 860;
    bool maximized = false;
};

Placement load_placement() {
    Placement p;
    FILE* f = _wfopen(g_placement_file.c_str(), L"r");
    if (!f) return p;
    int x, y, w, h, m;
    if (fscanf(f, "%d %d %d %d %d", &x, &y, &w, &h, &m) == 5) {
        RECT r{x, y, x + w, y + h};
        if (w >= 700 && h >= 480 && MonitorFromRect(&r, MONITOR_DEFAULTTONULL)) {
            p.x = x;
            p.y = y;
            p.w = w;
            p.h = h;
            p.maximized = m != 0;
        }
    }
    fclose(f);
    return p;
}

void save_placement(HWND hwnd) {
    WINDOWPLACEMENT wp{};
    wp.length = sizeof(wp);
    if (!GetWindowPlacement(hwnd, &wp)) return;
    const RECT& r = wp.rcNormalPosition;
    FILE* f = _wfopen(g_placement_file.c_str(), L"w");
    if (!f) return;
    fprintf(f, "%ld %ld %ld %ld %d\n", r.left, r.top, r.right - r.left, r.bottom - r.top,
            wp.showCmd == SW_SHOWMAXIMIZED ? 1 : 0);
    fclose(f);
}

// --------------------------------------------------------------------------------------
// WebView2 bring-up
// --------------------------------------------------------------------------------------
void resize_webview() {
    if (!g_ctrl || !g_hwnd) return;
    RECT rc{};
    GetClientRect(g_hwnd, &rc);
    g_ctrl->put_Bounds(rc);
}

void save_preview_png() {
    if (!g_wv || g_opt.screenshot_path.empty()) return;
    IStream* stream = nullptr;
    if (FAILED(SHCreateStreamOnFileW(g_opt.screenshot_path.c_str(), STGM_CREATE | STGM_WRITE, &stream))) {
        PostMessageW(g_hwnd, WM_APP_SHOT_DONE, 0, 0);
        return;
    }
    auto* cb = make_cb<ICoreWebView2CapturePreviewCompletedHandler, HRESULT>(
        KIID_ICoreWebView2CapturePreviewCompletedHandler, [stream](HRESULT) -> HRESULT {
            stream->Release();
            PostMessageW(g_hwnd, WM_APP_SHOT_DONE, 0, 0);
            return S_OK;
        });
    HRESULT hr = g_wv->CapturePreview(COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG, stream, cb);
    cb->Release();
    if (FAILED(hr)) {
        stream->Release();
        PostMessageW(g_hwnd, WM_APP_SHOT_DONE, 0, 0);
    }
}

void configure_webview() {
    ICoreWebView2Settings* st = nullptr;
    if (SUCCEEDED(g_wv->get_Settings(&st)) && st) {
        st->put_AreDevToolsEnabled(g_opt.devtools ? TRUE : FALSE);
        st->put_AreDefaultContextMenusEnabled(g_opt.devtools ? TRUE : FALSE);
        st->put_IsStatusBarEnabled(FALSE);
        st->put_IsZoomControlEnabled(FALSE);
        st->put_IsBuiltInErrorPageEnabled(FALSE);
        st->put_AreDefaultScriptDialogsEnabled(TRUE);
        ICoreWebView2Settings3* s3 = nullptr;
        if (SUCCEEDED(st->QueryInterface(KIID_ICoreWebView2Settings3, reinterpret_cast<void**>(&s3))) && s3) {
            s3->put_AreBrowserAcceleratorKeysEnabled(g_opt.devtools ? TRUE : FALSE);  // blocks F5 / Ctrl+R / Ctrl+P ...
            s3->Release();
        }
        st->Release();
    }
    ICoreWebView2Controller2* c2 = nullptr;
    if (SUCCEEDED(g_ctrl->QueryInterface(KIID_ICoreWebView2Controller2, reinterpret_cast<void**>(&c2))) && c2) {
        COREWEBVIEW2_COLOR bg{255, 9, 13, 22};  // ink-void: no white flash while the page paints
        c2->put_DefaultBackgroundColor(bg);
        c2->Release();
    }

    EventRegistrationToken tok{};
    g_wv->add_NewWindowRequested(
        make_cb<ICoreWebView2NewWindowRequestedEventHandler, ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs*>(
            KIID_ICoreWebView2NewWindowRequestedEventHandler,
            [](ICoreWebView2*, ICoreWebView2NewWindowRequestedEventArgs* args) -> HRESULT {
                args->put_Handled(TRUE);  // external links open in the user's default browser, never inside the app
                LPWSTR uri = nullptr;
                if (SUCCEEDED(args->get_Uri(&uri)) && uri) {
                    if (_wcsnicmp(uri, L"http://", 7) == 0 || _wcsnicmp(uri, L"https://", 8) == 0) {
                        ShellExecuteW(nullptr, L"open", uri, nullptr, nullptr, SW_SHOWNORMAL);
                    }
                    CoTaskMemFree(uri);
                }
                return S_OK;
            }),
        &tok);

    g_wv->add_ProcessFailed(
        make_cb<ICoreWebView2ProcessFailedEventHandler, ICoreWebView2*, ICoreWebView2ProcessFailedEventArgs*>(
            KIID_ICoreWebView2ProcessFailedEventHandler,
            [](ICoreWebView2* sender, ICoreWebView2ProcessFailedEventArgs*) -> HRESULT {
                sender->Reload();  // renderer crash -> transparently recover
                return S_OK;
            }),
        &tok);

    g_wv->add_NavigationCompleted(
        make_cb<ICoreWebView2NavigationCompletedEventHandler, ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs*>(
            KIID_ICoreWebView2NavigationCompletedEventHandler,
            [](ICoreWebView2*, ICoreWebView2NavigationCompletedEventArgs* a) -> HRESULT {
                BOOL ok = FALSE;
                a->get_IsSuccess(&ok);
                g_ready = ok != FALSE;
                if (ok && !g_opt.screenshot_path.empty()) SetTimer(g_hwnd, kShotTimer, 6000, nullptr);
                if (g_ctrl) g_ctrl->put_IsVisible(TRUE);
                return S_OK;
            }),
        &tok);

    resize_webview();
    std::wstring wurl = utf8_to_wide(g_opt.url);
    g_wv->Navigate(wurl.c_str());
}

bool webview_runtime_present() {
    if (!g_loader) return false;
    auto fn = reinterpret_cast<GetVerFn>(GetProcAddress(g_loader, "GetAvailableCoreWebView2BrowserVersionString"));
    if (!fn) return false;
    LPWSTR ver = nullptr;
    HRESULT hr = fn(nullptr, &ver);
    bool ok = SUCCEEDED(hr) && ver && *ver;
    if (ver) CoTaskMemFree(ver);
    return ok;
}

bool start_webview() {
    if (!g_loader) return false;
    auto create = reinterpret_cast<CreateEnvFn>(GetProcAddress(g_loader, "CreateCoreWebView2EnvironmentWithOptions"));
    if (!create) return false;

    // Chromium switches: allow audio without a click (voice reader), trim background work, adapt to weak PCs.
    std::wstring args = L"--autoplay-policy=no-user-gesture-required --disable-background-networking "
                        L"--disable-features=msSmartScreenProtection,Translate --disable-component-update";
    if (g_opt.low_end) args += L" --enable-low-end-device-mode --renderer-process-limit=2 --disable-smooth-scrolling";
    SetEnvironmentVariableW(L"WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS", args.c_str());

    std::wstring udf = g_opt.data_root + L"\\webview";
    auto* env_cb = make_cb<ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler, HRESULT, ICoreWebView2Environment*>(
        KIID_ICoreWebView2CreateCoreWebView2EnvironmentCompletedHandler,
        [](HRESULT hr, ICoreWebView2Environment* env) -> HRESULT {
            if (FAILED(hr) || !env) {
                set_status(L"Could not start the display engine.");
                return hr;
            }
            auto* ctrl_cb = make_cb<ICoreWebView2CreateCoreWebView2ControllerCompletedHandler, HRESULT, ICoreWebView2Controller*>(
                KIID_ICoreWebView2CreateCoreWebView2ControllerCompletedHandler,
                [](HRESULT hr2, ICoreWebView2Controller* ctrl) -> HRESULT {
                    if (FAILED(hr2) || !ctrl) {
                        set_status(L"Could not create the app view.");
                        return hr2;
                    }
                    g_ctrl = ctrl;
                    g_ctrl->AddRef();
                    g_ctrl->get_CoreWebView2(&g_wv);
                    if (g_wv) configure_webview();
                    return S_OK;
                });
            HRESULT r = env->CreateCoreWebView2Controller(g_hwnd, ctrl_cb);
            ctrl_cb->Release();
            return r;
        });
    HRESULT hr = create(nullptr, udf.c_str(), nullptr, env_cb);
    env_cb->Release();
    return SUCCEEDED(hr);
}

// --------------------------------------------------------------------------------------
// Fallbacks: install runtime via bootstrapper, then Edge --app window
// --------------------------------------------------------------------------------------
std::wstring find_edge() {
    wchar_t buf[MAX_PATH * 2];
    DWORD sz = sizeof(buf);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\msedge.exe", nullptr,
                     RRF_RT_REG_SZ, nullptr, buf, &sz) == ERROR_SUCCESS &&
        PathFileExistsW(buf)) {
        return buf;
    }
    for (const wchar_t* env : {L"ProgramFiles(x86)", L"ProgramFiles"}) {
        wchar_t base[MAX_PATH];
        if (GetEnvironmentVariableW(env, base, MAX_PATH)) {
            std::wstring p = std::wstring(base) + L"\\Microsoft\\Edge\\Application\\msedge.exe";
            if (PathFileExistsW(p.c_str())) return p;
        }
    }
    return {};
}

int run_edge_app_fallback() {
    std::wstring edge = find_edge();
    if (edge.empty()) {
        ShellExecuteW(nullptr, L"open", utf8_to_wide(g_opt.url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        MessageBoxW(nullptr,
                    L"MangaLore opened in your default browser because Microsoft Edge WebView2 is not available.\n\n"
                    L"Keep this message open while you read. Click OK to quit MangaLore.",
                    L"MangaLore", MB_OK | MB_ICONINFORMATION);
        return 0;
    }
    std::wstring cmd = L"\"" + edge + L"\" --app=" + utf8_to_wide(g_opt.url) + L" --user-data-dir=\"" +
                       g_opt.data_root + L"\\edge-profile\" --no-first-run --no-default-browser-check "
                       L"--window-size=1360,860 --autoplay-policy=no-user-gesture-required";
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(0);
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return 1;
    WaitForSingleObject(pi.hProcess, INFINITE);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return 0;
}

void install_runtime_async() {
    std::wstring boot = (exe_dir() / L"MicrosoftEdgeWebview2Setup.exe").wstring();
    std::thread([boot]() {
        if (PathFileExistsW(boot.c_str())) {
            std::wstring cmd = L"\"" + boot + L"\" /silent /install";
            STARTUPINFOW si{};
            si.cb = sizeof(si);
            si.dwFlags = STARTF_USESHOWWINDOW;
            si.wShowWindow = SW_HIDE;
            PROCESS_INFORMATION pi{};
            std::vector<wchar_t> buf(cmd.begin(), cmd.end());
            buf.push_back(0);
            if (CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
                WaitForSingleObject(pi.hProcess, 180000);
                CloseHandle(pi.hProcess);
                CloseHandle(pi.hThread);
            }
        }
        if (g_hwnd) PostMessageW(g_hwnd, WM_APP_RUNTIME_READY, 0, 0);
    }).detach();
}

// --------------------------------------------------------------------------------------
// Window procedure
// --------------------------------------------------------------------------------------
bool g_use_edge_fallback = false;

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            RECT rc;
            GetClientRect(hwnd, &rc);
            HBRUSH br = CreateSolidBrush(RGB(9, 13, 22));
            FillRect(dc, &rc, br);
            DeleteObject(br);
            if (!g_ready) {
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, RGB(248, 250, 252));
                HFONT font = CreateFontW(-28, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                         CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
                HGDIOBJ old = SelectObject(dc, font);
                RECT title = rc;
                title.top = rc.bottom / 2 - 40;
                DrawTextW(dc, L"MANGALORE", -1, &title, DT_CENTER | DT_SINGLELINE);
                SelectObject(dc, old);
                DeleteObject(font);
                HFONT f2 = CreateFontW(-15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH, L"Segoe UI");
                old = SelectObject(dc, f2);
                SetTextColor(dc, RGB(203, 213, 225));
                RECT sub = rc;
                sub.top = rc.bottom / 2 + 6;
                DrawTextW(dc, g_status.c_str(), -1, &sub, DT_CENTER | DT_SINGLELINE);
                SelectObject(dc, old);
                DeleteObject(f2);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_SIZE:
            resize_webview();
            return 0;
        case WM_MOVE:
        case WM_MOVING:
            if (g_ctrl) g_ctrl->NotifyParentWindowPositionChanged();
            return 0;
        case WM_SETFOCUS:
            if (g_ctrl) g_ctrl->MoveFocus(COREWEBVIEW2_MOVE_FOCUS_REASON_PROGRAMMATIC);
            return 0;
        case WM_GETMINMAXINFO: {
            auto* mm = reinterpret_cast<MINMAXINFO*>(lp);
            mm->ptMinTrackSize.x = 900;
            mm->ptMinTrackSize.y = 600;
            return 0;
        }
        case WM_TIMER:
            if (wp == kShotTimer) {
                KillTimer(hwnd, kShotTimer);
                save_preview_png();
            }
            return 0;
        case WM_APP_SHOT_DONE:
            DestroyWindow(hwnd);
            return 0;
        case WM_APP_RUNTIME_READY:
            if (webview_runtime_present() && start_webview()) {
                set_status(L"Loading your library...");
            } else {
                g_use_edge_fallback = true;
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_CLOSE:
            save_placement(hwnd);
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

}  // namespace

bool activate_existing_instance() {
    HANDLE mtx = CreateMutexW(nullptr, TRUE, L"Local\\MangaLore.SingleInstance.v1");
    if (mtx && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(kWndClass, nullptr);
        if (other) {
            if (IsIconic(other)) ShowWindow(other, SW_RESTORE);
            SetForegroundWindow(other);
        }
        return true;
    }
    return false;  // mutex stays owned for the lifetime of this process
}

int run_desktop_host(const HostOptions& opt) {
    // Enable crisp Per-Monitor V2 DPI scaling on Windows 10/11 (safe dynamic lookup for older builds)
    using SetDpiCtxFn = BOOL(WINAPI*)(HANDLE);
    if (auto fn = reinterpret_cast<SetDpiCtxFn>(
            GetProcAddress(GetModuleHandleW(L"user32.dll"), "SetProcessDpiAwarenessContext"))) {
        fn(reinterpret_cast<HANDLE>(static_cast<intptr_t>(-4)));  // DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2
    } else {
        SetProcessDPIAware();
    }

    g_opt = opt;
    g_inst = GetModuleHandleW(nullptr);
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path(opt.data_root), ec);
    g_placement_file = opt.data_root + L"\\window.txt";

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WndProc;
    wc.hInstance = g_inst;
    wc.lpszClassName = kWndClass;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(g_inst, MAKEINTRESOURCEW(1));
    wc.hIconSm = LoadIconW(g_inst, MAKEINTRESOURCEW(1));
    RegisterClassExW(&wc);

    Placement pl = load_placement();
    g_hwnd = CreateWindowExW(0, kWndClass, opt.title.c_str(), WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, pl.x, pl.y, pl.w, pl.h,
                             nullptr, nullptr, g_inst, nullptr);
    if (!g_hwnd) return 1;
    // Enable dark native titlebar on Windows 10 (20H1+) / Windows 11 (safe no-op on older builds)
    BOOL dark_bar = TRUE;
    DwmSetWindowAttribute(g_hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark_bar, sizeof(dark_bar));
    ShowWindow(g_hwnd, pl.maximized ? SW_SHOWMAXIMIZED : SW_SHOW);
    UpdateWindow(g_hwnd);

    g_loader = LoadLibraryW((exe_dir() / L"WebView2Loader.dll").c_str());
    if (!g_loader) g_loader = LoadLibraryW(L"WebView2Loader.dll");

    bool started = false;
    if (g_loader) {
        if (webview_runtime_present()) {
            started = start_webview();
        } else {
            set_status(L"Installing Microsoft WebView2 (one time, needs internet)...");
            install_runtime_async();
            started = true;  // WM_APP_RUNTIME_READY continues (or falls back)
        }
    }
    if (!started) g_use_edge_fallback = true;

    MSG m;
    if (!g_use_edge_fallback) {
        while (GetMessageW(&m, nullptr, 0, 0) > 0) {
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
    } else {
        DestroyWindow(g_hwnd);
    }

    if (g_use_edge_fallback) return run_edge_app_fallback();
    return static_cast<int>(m.wParam);
}

}  // namespace koma
