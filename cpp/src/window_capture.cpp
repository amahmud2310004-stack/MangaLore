#include "window_capture.hpp"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <dwmapi.h>

#include <algorithm>
#include <cmath>

#include "paths.hpp"

namespace koma {

namespace {

constexpr UINT kPwClientOnly = 0x1;
constexpr UINT kPwRenderFullContent = 0x2;

std::string window_title(HWND h) {
    wchar_t buf[512];
    int n = GetWindowTextW(h, buf, 512);
    return wide_to_utf8(std::wstring(buf, n > 0 ? n : 0));
}

std::wstring window_class(HWND h) {
    wchar_t buf[256];
    int n = GetClassNameW(h, buf, 256);
    return std::wstring(buf, n > 0 ? n : 0);
}

std::string window_app_name(HWND h) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    std::string out;
    if (p) {
        wchar_t path[MAX_PATH * 2];
        DWORD sz = MAX_PATH * 2;
        if (QueryFullProcessImageNameW(p, 0, path, &sz)) {
            std::wstring w(path, sz);
            size_t slash = w.find_last_of(L"\\/");
            if (slash != std::wstring::npos) w = w.substr(slash + 1);
            size_t dot = w.find_last_of(L'.');
            if (dot != std::wstring::npos) w = w.substr(0, dot);
            out = wide_to_utf8(w);
        }
        CloseHandle(p);
    }
    return out;
}

bool is_browser_class(const std::wstring& cls) {
    return cls == L"Chrome_WidgetWin_1" || cls == L"MozillaWindowClass";
}

double window_scale(HWND h) {
    using Fn = UINT(WINAPI*)(HWND);
    static Fn fn = reinterpret_cast<Fn>(GetProcAddress(GetModuleHandleW(L"user32.dll"), "GetDpiForWindow"));
    UINT dpi = fn ? fn(h) : 96;
    return dpi > 0 ? dpi / 96.0 : 1.0;
}

bool window_is_fullscreen(HWND h) {
    RECT wr{};
    if (!GetWindowRect(h, &wr)) return false;
    HMONITOR mon = MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) return false;
    return wr.left <= mi.rcMonitor.left && wr.top <= mi.rcMonitor.top && wr.right >= mi.rcMonitor.right &&
           wr.bottom >= mi.rcMonitor.bottom;
}

struct EnumCtx {
    std::vector<CapWindow>* out;
    DWORD self_pid;
};

BOOL CALLBACK enum_proc(HWND h, LPARAM lp) {
    auto* ctx = reinterpret_cast<EnumCtx*>(lp);
    if (!IsWindowVisible(h) || IsIconic(h)) return TRUE;
    if (GetWindowLongPtrW(h, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == ctx->self_pid) return TRUE;
    BOOL cloaked = FALSE;
    if (SUCCEEDED(DwmGetWindowAttribute(h, 14 /*DWMWA_CLOAKED*/, &cloaked, sizeof(cloaked))) && cloaked) return TRUE;
    std::string title = window_title(h);
    if (title.empty()) return TRUE;
    RECT rc{};
    GetClientRect(h, &rc);
    int w = rc.right - rc.left, hgt = rc.bottom - rc.top;
    if (w < 300 || hgt < 200) return TRUE;
    CapWindow cw;
    cw.id = static_cast<uint64_t>(reinterpret_cast<uintptr_t>(h));
    cw.title = title;
    cw.app = window_app_name(h);
    cw.width = w;
    cw.height = hgt;
    cw.browser = is_browser_class(window_class(h));
    ctx->out->push_back(std::move(cw));
    return TRUE;
}

/** True when every sampled pixel is (almost) black: PrintWindow returns black for some GPU-composited apps. */
bool looks_blank(const ImageBGR& img) {
    if (img.empty()) return true;
    const size_t px = static_cast<size_t>(img.width) * img.height;
    const size_t step = std::max<size_t>(1, px / 4000);
    size_t lit = 0, n = 0;
    for (size_t i = 0; i < px; i += step) {
        ++n;
        if (img.data[i * 3] > 6 || img.data[i * 3 + 1] > 6 || img.data[i * 3 + 2] > 6) ++lit;
    }
    return n > 0 && lit * 200 < n;
}

ImageBGR from_bgra(const uint8_t* bgra, int w, int h) {
    ImageBGR out;
    out.width = w;
    out.height = h;
    out.data.resize(static_cast<size_t>(w) * h * 3);
    const size_t n = static_cast<size_t>(w) * h;
    for (size_t i = 0; i < n; ++i) {
        out.data[i * 3 + 0] = bgra[i * 4 + 0];
        out.data[i * 3 + 1] = bgra[i * 4 + 1];
        out.data[i * 3 + 2] = bgra[i * 4 + 2];
    }
    return out;
}

ImageBGR grab(HWND hwnd, std::string* err) {
    RECT rc{};
    int w = 0, h = 0;
    POINT origin{0, 0};
    if (hwnd) {
        GetClientRect(hwnd, &rc);
        w = rc.right - rc.left;
        h = rc.bottom - rc.top;
        ClientToScreen(hwnd, &origin);
    } else {
        w = GetSystemMetrics(SM_CXSCREEN);
        h = GetSystemMetrics(SM_CYSCREEN);
    }
    if (w < 16 || h < 16 || w > 16000 || h > 16000) {
        if (err) *err = "Window has no visible area (is it minimized?)";
        return {};
    }

    HDC screen = GetDC(nullptr);
    HDC mem = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = w;
    bi.bmiHeader.biHeight = -h;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    ImageBGR out;
    if (bmp && bits) {
        HGDIOBJ old = SelectObject(mem, bmp);
        bool ok = false;
        if (hwnd) {
            ok = PrintWindow(hwnd, mem, kPwClientOnly | kPwRenderFullContent) != 0;
            if (ok) out = from_bgra(static_cast<const uint8_t*>(bits), w, h);
        }
        if (!hwnd || !ok || looks_blank(out)) {
            BitBlt(mem, 0, 0, w, h, screen, origin.x, origin.y, SRCCOPY | CAPTUREBLT);
            out = from_bgra(static_cast<const uint8_t*>(bits), w, h);
        }
        SelectObject(mem, old);
    } else if (err) {
        *err = "Could not allocate capture buffer";
    }
    if (bmp) DeleteObject(bmp);
    DeleteDC(mem);
    ReleaseDC(nullptr, screen);
    return out;
}

}  // namespace

std::vector<CapWindow> list_capture_windows() {
    std::vector<CapWindow> out;
    EnumCtx ctx{&out, GetCurrentProcessId()};
    EnumWindows(enum_proc, reinterpret_cast<LPARAM>(&ctx));
    std::sort(out.begin(), out.end(), [](const CapWindow& a, const CapWindow& b) {
        if (a.browser != b.browser) return a.browser;  // browsers first: that is where manga sites live
        return a.title < b.title;
    });
    return out;
}

ImageBGR capture_window(uint64_t hwnd_id, int crop_top, std::string* err) {
    HWND hwnd = reinterpret_cast<HWND>(static_cast<uintptr_t>(hwnd_id));
    if (hwnd_id != 0 && !IsWindow(hwnd)) {
        if (err) *err = "That window was closed";
        return {};
    }
    if (hwnd_id != 0 && IsIconic(hwnd)) {
        if (err) *err = "That window is minimized - restore it so MangaLore can see the page";
        return {};
    }
    ImageBGR img = grab(hwnd_id ? hwnd : nullptr, err);
    if (img.empty()) return img;

    if (crop_top < 0) {
        crop_top = 0;
        if (hwnd_id != 0 && is_browser_class(window_class(hwnd)) && !window_is_fullscreen(hwnd)) {
            crop_top = static_cast<int>(std::lround(96.0 * window_scale(hwnd)));
        }
    }
    crop_top = std::clamp(crop_top, 0, static_cast<int>(img.height * 0.6));
    if (crop_top > 0) img = crop_bgr(img, 0, crop_top, img.width, img.height);
    return img;
}

}  // namespace koma
