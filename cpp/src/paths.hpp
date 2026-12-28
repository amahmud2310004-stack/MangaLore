#pragma once

#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace koma {

namespace fs = std::filesystem;

namespace detail {
inline std::mutex& resource_roots_mu() {
    static std::mutex mu;
    return mu;
}
inline std::vector<fs::path>& custom_resource_roots() {
    static std::vector<fs::path> roots;
    return roots;
}
}  // namespace detail

/** Register prioritized search roots (e.g. Android data_root + extracted asset_root). */
inline void set_resource_roots(std::vector<fs::path> roots) {
    std::lock_guard<std::mutex> lk(detail::resource_roots_mu());
    detail::custom_resource_roots() = std::move(roots);
}

inline fs::path exe_dir() {
#ifdef _WIN32
    wchar_t buf[MAX_PATH * 4]{};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH * 4);
    if (n == 0) return fs::current_path();
    return fs::path(buf).parent_path();
#else
    {
        std::lock_guard<std::mutex> lk(detail::resource_roots_mu());
        if (!detail::custom_resource_roots().empty()) return detail::custom_resource_roots().front();
    }
    return fs::current_path();
#endif
}

/** Search candidate relative paths from registered roots, exe_dir, and current_path to locate assets/models. */
inline fs::path find_resource(const std::vector<std::string>& rel_candidates) {
    std::vector<fs::path> roots;
    {
        std::lock_guard<std::mutex> lk(detail::resource_roots_mu());
        roots = detail::custom_resource_roots();
    }
#ifdef _WIN32
    const fs::path base = exe_dir();
    const fs::path cwd = fs::current_path();
    roots.push_back(base);
    roots.push_back(base.parent_path());
    roots.push_back(base.parent_path().parent_path());
    roots.push_back(cwd);
    roots.push_back(cwd.parent_path());
#else
    if (roots.empty()) {
        const fs::path cwd = fs::current_path();
        roots.push_back(cwd);
        roots.push_back(cwd.parent_path());
    }
#endif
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
#ifdef _WIN32
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), out.data(), n);
    return out;
#else
    return std::wstring(s.begin(), s.end());
#endif
}

inline std::string wide_to_utf8(const std::wstring& w) {
    if (w.empty()) return {};
#ifdef _WIN32
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()), out.data(), n, nullptr, nullptr);
    return out;
#else
    std::string out;
    out.reserve(w.size());
    for (wchar_t ch : w) out.push_back(static_cast<char>(ch & 0xFF));
    return out;
#endif
}

}  // namespace koma
