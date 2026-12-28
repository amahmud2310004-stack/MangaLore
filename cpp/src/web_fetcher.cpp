#include "web_fetcher.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <regex>
#include <stdexcept>
#include <unordered_set>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#endif

#include "../third_party/json.hpp"
#include "paths.hpp"
#include "platform_hooks.hpp"

namespace koma {

namespace {

using json = nlohmann::json;

std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        if (static_cast<unsigned char>(c) < 128) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string trim_copy(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool ends_with_image_ext(const std::string& url) {
    std::string low = to_lower_ascii(url);
    size_t q = low.find_first_of("?#");
    if (q != std::string::npos) low = low.substr(0, q);
    for (const char* ext : {".png", ".jpg", ".jpeg", ".webp", ".bmp"}) {
        size_t elen = std::strlen(ext);
        if (low.size() >= elen && low.compare(low.size() - elen, elen, ext) == 0) return true;
    }
    return false;
}

std::string resolve_relative_url(const std::string& base_url, const std::string& raw_ref) {
    std::string ref = trim_copy(raw_ref);
    if (ref.empty() || ref.rfind("data:", 0) == 0 || ref.rfind("javascript:", 0) == 0) return "";
    if (ref.rfind("http://", 0) == 0 || ref.rfind("https://", 0) == 0) return ref;

    // Extract scheme://host from base_url
    size_t scheme_end = base_url.find("://");
    if (scheme_end == std::string::npos) return "";
    std::string scheme = base_url.substr(0, scheme_end);
    size_t host_start = scheme_end + 3;
    size_t path_start = base_url.find('/', host_start);
    std::string origin = (path_start == std::string::npos) ? base_url : base_url.substr(0, path_start);

    if (ref.rfind("//", 0) == 0) return scheme + ":" + ref;
    if (ref[0] == '/') return origin + ref;

    // Relative to directory of base_url
    size_t last_slash = base_url.rfind('/');
    if (last_slash == std::string::npos || last_slash < host_start) return origin + "/" + ref;
    return base_url.substr(0, last_slash + 1) + ref;
}

bool looks_like_ui_junk_image(const std::string& url) {
    std::string low = to_lower_ascii(url);
    if (low.find(".svg") != std::string::npos || low.find(".ico") != std::string::npos ||
        low.find(".gif") != std::string::npos) {
        return true;
    }
    for (const char* bad : {"logo", "avatar", "icon", "favicon", "banner", "spinner", "loading", "ads/", "/ads", "pixel", "emoji", "badge"}) {
        if (low.find(bad) != std::string::npos) return true;
    }
    return false;
}

}  // namespace

std::vector<uint8_t> http_get_bytes(const std::string& url, const std::string& referer, int* out_status) {
#ifdef _WIN32
    std::wstring wurl = utf8_to_wide(url);
    URL_COMPONENTS uc{};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[512]{};
    wchar_t path[2048]{};
    uc.lpszHostName = host;
    uc.dwHostNameLength = 512;
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = 2048;

    if (!WinHttpCrackUrl(wurl.c_str(), static_cast<DWORD>(wurl.size()), 0, &uc)) {
        throw std::runtime_error("Invalid URL: " + url);
    }
    bool is_https = (uc.nScheme == INTERNET_SCHEME_HTTPS);
    if (uc.nScheme != INTERNET_SCHEME_HTTPS && uc.nScheme != INTERNET_SCHEME_HTTP) {
        throw std::runtime_error("Only http:// and https:// URLs are supported");
    }

    HINTERNET hSession = WinHttpOpen(L"KomaVoiceCpp/1.0 (Windows NT 10.0; Win64; x64)",
                                     WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) throw std::runtime_error("WinHttpOpen failed");
    struct Guard {
        HINTERNET s = nullptr, c = nullptr, r = nullptr;
        ~Guard() {
            if (r) WinHttpCloseHandle(r);
            if (c) WinHttpCloseHandle(c);
            if (s) WinHttpCloseHandle(s);
        }
    } g{hSession};

    WinHttpSetTimeouts(hSession, 8000, 10000, 25000, 25000);
    g.c = WinHttpConnect(hSession, host, uc.nPort, 0);
    if (!g.c) throw std::runtime_error("Could not connect to host");

    DWORD flags = is_https ? WINHTTP_FLAG_SECURE : 0;
    g.r = WinHttpOpenRequest(g.c, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!g.r) throw std::runtime_error("WinHttpOpenRequest failed");

    std::wstring hdrs = L"Accept: */*\r\n";
    if (!referer.empty()) {
        hdrs += L"Referer: " + utf8_to_wide(referer) + L"\r\n";
    }
    if (!WinHttpSendRequest(g.r, hdrs.c_str(), static_cast<DWORD>(-1), WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(g.r, nullptr)) {
        throw std::runtime_error("Network request failed (offline or blocked by site — use Pick Browser Tab instead)");
    }

    DWORD status = 0, ssz = sizeof(status);
    WinHttpQueryHeaders(g.r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &ssz, WINHTTP_NO_HEADER_INDEX);
    if (out_status) *out_status = static_cast<int>(status);

    std::vector<uint8_t> body;
    constexpr size_t kMaxBytes = 32 * 1024 * 1024;
    DWORD avail = 0;
    while (WinHttpQueryDataAvailable(g.r, &avail) && avail > 0) {
        if (body.size() + avail > kMaxBytes) throw std::runtime_error("Remote resource too large (>32 MB)");
        size_t old_sz = body.size();
        body.resize(old_sz + avail);
        DWORD read = 0;
        if (!WinHttpReadData(g.r, body.data() + old_sz, avail, &read)) break;
        body.resize(old_sz + read);
    }

    if (status == 403 || status == 401 || status == 429 || status == 503) {
        throw std::runtime_error("Site returned HTTP " + std::to_string(status) +
                                 " (protected or rate-limited). Use 'Pick Browser Tab' to listen directly from your open browser tab!");
    }
    if (status < 200 || status >= 300) {
        throw std::runtime_error("Remote URL returned HTTP " + std::to_string(status));
    }
    return body;
#else
    if (!platform_hooks().http_get) {
        throw std::runtime_error("HTTP client bridge not available");
    }
    int status = 0;
    auto body = platform_hooks().http_get(url, referer, &status);
    if (out_status) *out_status = status;
    if (status == 403 || status == 401 || status == 429 || status == 503) {
        throw std::runtime_error("Site returned HTTP " + std::to_string(status) +
                                 " (protected or rate-limited). Use the built-in Manga Browser tab to read live!");
    }
    if (status < 200 || status >= 300) {
        throw std::runtime_error(status <= 0 ? "Network request failed (check connection or use built-in Manga Browser)"
                                             : ("Remote URL returned HTTP " + std::to_string(status)));
    }
    return body;
#endif
}

WebChapterInfo resolve_web_chapter(const std::string& raw_url) {
    std::string url = trim_copy(raw_url);
    if (url.empty()) throw std::runtime_error("URL is empty");
    if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) {
        throw std::runtime_error("URL must start with http:// or https://");
    }

    WebChapterInfo info;
    info.source_url = url;

    // 1. Direct single image URL
    if (ends_with_image_ext(url)) {
        info.title = "Web Manga Page";
        size_t sl = url.rfind('/');
        if (sl != std::string::npos && sl + 1 < url.size()) {
            std::string tail = url.substr(sl + 1);
            size_t q = tail.find_first_of("?#");
            if (q != std::string::npos) tail = tail.substr(0, q);
            if (!tail.empty()) info.title = tail;
        }
        info.image_urls.push_back(url);
        return info;
    }

    // 2. MangaDex official public API support (https://mangadex.org/chapter/<uuid>)
    std::smatch md_match;
    static const std::regex kMdRe(R"(mangadex\.org/chapter/([0-9a-fA-F-]{36}))");
    if (std::regex_search(url, md_match, kMdRe)) {
        std::string chap_uuid = md_match[1].str();
        auto raw_srv = http_get_bytes("https://api.mangadex.org/at-home/server/" + chap_uuid);
        json srv = json::parse(raw_srv.begin(), raw_srv.end());
        std::string base = srv.value("baseUrl", std::string{});
        const auto& ch = srv.at("chapter");
        std::string hash = ch.value("hash", std::string{});
        // Prefer dataSaver on potato PCs if data is absent, otherwise crisp full data
        std::string quality = "data";
        std::vector<std::string> files = ch.value("data", std::vector<std::string>{});
        if (files.empty()) {
            quality = "data-saver";
            files = ch.value("dataSaver", std::vector<std::string>{});
        }
        if (base.empty() || hash.empty() || files.empty()) {
            throw std::runtime_error("MangaDex chapter has no externally readable pages (may be externally hosted). Use Pick Browser Tab instead.");
        }
        info.title = "MangaDex Chapter " + chap_uuid.substr(0, 8);
        try {
            auto meta_raw = http_get_bytes("https://api.mangadex.org/chapter/" + chap_uuid);
            json mj = json::parse(meta_raw.begin(), meta_raw.end());
            const auto& attr = mj["data"]["attributes"];
            std::string ch_num = attr.contains("chapter") && attr["chapter"].is_string() ? attr["chapter"].get<std::string>() : "";
            std::string ch_title = attr.contains("title") && attr["title"].is_string() ? attr["title"].get<std::string>() : "";
            if (!ch_num.empty() || !ch_title.empty()) {
                info.title = "Ch. " + ch_num + (ch_title.empty() ? "" : " — " + ch_title);
            }
        } catch (...) {}

        for (const auto& f : files) {
            info.image_urls.push_back(base + "/" + quality + "/" + hash + "/" + f);
        }
        return info;
    }

    // 3. Generic static HTML manga reader page: extract ordered <img> URLs
    auto html_bytes = http_get_bytes(url);
    std::string html(html_bytes.begin(), html_bytes.end());

    // Extract <title>
    info.title = "Web Chapter";
    static const std::regex kTitleRe(R"(<title[^>]*>([^<]{1,120})</title>)", std::regex::icase);
    std::smatch tm;
    if (std::regex_search(html, tm, kTitleRe)) {
        std::string t = trim_copy(tm[1].str());
        if (!t.empty()) info.title = t;
    }

    static const std::regex kImgRe(
        R"(<img\b[^>]*?\b(?:data-src|data-lazy-src|data-original|src)\s*=\s*["']([^"']+)["'])",
        std::regex::icase);
    std::unordered_set<std::string> seen;
    auto begin = std::sregex_iterator(html.begin(), html.end(), kImgRe);
    auto end = std::sregex_iterator();
    for (auto it = begin; it != end; ++it) {
        std::string resolved = resolve_relative_url(url, (*it)[1].str());
        if (resolved.empty() || seen.count(resolved) || looks_like_ui_junk_image(resolved)) continue;
        if (!ends_with_image_ext(resolved) && resolved.find("image") == std::string::npos) continue;
        seen.insert(resolved);
        info.image_urls.push_back(resolved);
        if (info.image_urls.size() >= 120) break;
    }

    if (info.image_urls.empty()) {
        throw std::runtime_error(
            "No direct manga page images found in static HTML (site likely renders pages via JavaScript). "
            "Use 'Pick Browser Tab' to listen directly from your open browser tab!");
    }
    return info;
}

ImageBGR fetch_web_page_image(const std::string& image_url, const std::string& referer) {
    auto bytes = http_get_bytes(image_url, referer);
    if (bytes.empty()) return {};
    return decode_image_memory(bytes.data(), bytes.size());
}

}  // namespace koma
