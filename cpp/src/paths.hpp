#pragma once

#include <filesystem>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

namespace koma {

namespace fs = std::filesystem;

inline fs::path exe_dir() {
    wchar_t buf[MAX_PATH * 4]{};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH * 4);
    if (n == 0) return fs::current_path();
    return fs::path(buf).parent_path();
}

/** Search candidate relative paths from exe_dir and current_path to locate bundled or dev assets/models. */
inline fs::path find_resource(const std::vector<std::string>& rel_candidates) {
    const fs::path base = exe_dir();
    const fs::path cwd = fs::current_path();
    const std::vector<fs::path> roots = {
        base,
        base.parent_path(),
        base.parent_path().parent_path(),
        cwd,
        cwd.parent_path(),
    };
    for (const auto& root : roots) {
        if (root.empty()) continue;
        for (const auto& rel : rel_candidates) {
            std::error_code ec;
            fs::path p = root / fs::path(rel);
            if (fs::exists(p, ec)) return fs::weakly_canonical(p, ec);
        }
    }
    return {};
}

inline std::wstring utf8_to_wide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
}

inline std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
}

}  // namespace koma
