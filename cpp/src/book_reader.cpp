#include "book_reader.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include "../third_party/pdfium/fpdfview.h"
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <stdexcept>

#include "../third_party/miniz.h"
#include "platform_hooks.hpp"

namespace koma {

bool natural_less(const std::string& a, const std::string& b) {
    size_t i = 0, j = 0;
    while (i < a.size() && j < b.size()) {
        char ca = a[i] == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(a[i])));
        char cb = b[j] == '\\' ? '/' : static_cast<char>(std::tolower(static_cast<unsigned char>(b[j])));
        if (std::isdigit(static_cast<unsigned char>(ca)) && std::isdigit(static_cast<unsigned char>(cb))) {
            uint64_t na = 0, nb = 0;
            size_t i0 = i, j0 = j;
            while (i < a.size() && std::isdigit(static_cast<unsigned char>(a[i]))) na = na * 10 + (a[i++] - '0');
            while (j < b.size() && std::isdigit(static_cast<unsigned char>(b[j]))) nb = nb * 10 + (b[j++] - '0');
            if (na != nb) return na < nb;
            if ((i - i0) != (j - j0)) return (i - i0) < (j - j0);
        } else {
            if (ca != cb) return ca < cb;
            ++i;
            ++j;
        }
    }
    return a.size() < b.size();
}

static bool is_supported_image_ext(const std::string& name) {
    auto ext = std::filesystem::path(name).extension().string();
    for (auto& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".webp" || ext == ".bmp" || ext == ".tif" ||
           ext == ".tiff";
}

std::vector<std::string> inspect_cbz(const std::string& path) {
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_file(&zip, path.c_str(), 0)) {
        throw std::runtime_error("File is not a valid CBZ/ZIP archive");
    }
    std::vector<std::string> entries;
    const mz_uint count = mz_zip_reader_get_num_files(&zip);
    for (mz_uint i = 0; i < count; ++i) {
        if (mz_zip_reader_is_file_a_directory(&zip, i)) continue;
        mz_zip_archive_file_stat st{};
        if (!mz_zip_reader_file_stat(&zip, i, &st)) continue;
        std::string name(st.m_filename);
        // Skip __MACOSX and hidden dot-files
        bool skip = false;
        size_t pos = 0;
        while (pos < name.size()) {
            size_t slash = name.find_first_of("/\\", pos);
            std::string seg = (slash == std::string::npos) ? name.substr(pos) : name.substr(pos, slash - pos);
            if (seg == "__MACOSX" || (!seg.empty() && seg[0] == '.')) {
                skip = true;
                break;
            }
            if (slash == std::string::npos) break;
            pos = slash + 1;
        }
        if (!skip && is_supported_image_ext(name)) {
            entries.push_back(std::move(name));
        }
    }
    mz_zip_reader_end(&zip);
    std::sort(entries.begin(), entries.end(), natural_less);
    if (entries.empty()) throw std::runtime_error("CBZ archive contains no supported page images");
    return entries;
}

ImageBGR extract_cbz_page(const std::string& path, const std::string& entry_name) {
    mz_zip_archive zip{};
    if (!mz_zip_reader_init_file(&zip, path.c_str(), 0)) {
        throw std::runtime_error("Could not open CBZ archive");
    }
    size_t sz = 0;
    void* buf = mz_zip_reader_extract_file_to_heap(&zip, entry_name.c_str(), &sz, 0);
    mz_zip_reader_end(&zip);
    if (!buf || sz == 0) throw std::runtime_error("Failed to extract CBZ entry: " + entry_name);
    if (sz > 50ULL * 1024 * 1024) {
        mz_free(buf);
        throw std::runtime_error("CBZ page image exceeds 50 MB limit");
    }
    try {
        auto img = decode_image_memory(static_cast<const uint8_t*>(buf), sz);
        mz_free(buf);
        return img;
    } catch (...) {
        mz_free(buf);
        throw;
    }
}

// ---------------- Native PDF renderer (PDFium on Windows, Android PdfRenderer via PlatformHooks) ----------------
#ifdef _WIN32
namespace {
struct PdfApi {
    HMODULE mod = nullptr;
    void (*InitLibrary)() = nullptr;
    FPDF_DOCUMENT (*LoadDocument)(FPDF_STRING, FPDF_BYTESTRING) = nullptr;
    void (*CloseDocument)(FPDF_DOCUMENT) = nullptr;
    int (*GetPageCount)(FPDF_DOCUMENT) = nullptr;
    FPDF_PAGE (*LoadPage)(FPDF_DOCUMENT, int) = nullptr;
    void (*ClosePage)(FPDF_PAGE) = nullptr;
    double (*GetPageWidth)(FPDF_PAGE) = nullptr;
    double (*GetPageHeight)(FPDF_PAGE) = nullptr;
    FPDF_BITMAP (*BitmapCreate)(int, int, int) = nullptr;
    void (*BitmapFillRect)(FPDF_BITMAP, int, int, int, int, FPDF_DWORD) = nullptr;
    void (*RenderPageBitmap)(FPDF_BITMAP, FPDF_PAGE, int, int, int, int, int, int) = nullptr;
    void* (*BitmapGetBuffer)(FPDF_BITMAP) = nullptr;
    int (*BitmapGetStride)(FPDF_BITMAP) = nullptr;
    void (*BitmapDestroy)(FPDF_BITMAP) = nullptr;
};

PdfApi g_pdf;
std::mutex g_pdf_mu;  // PDFium is single-threaded

template <typename Fn>
bool load_sym(HMODULE m, const char* name, Fn& out) {
    out = reinterpret_cast<Fn>(GetProcAddress(m, name));
    return out != nullptr;
}
}  // namespace

bool init_pdfium(const std::string& dll_path) {
    std::lock_guard<std::mutex> lk(g_pdf_mu);
    if (g_pdf.mod) return true;
    HMODULE m = LoadLibraryA(dll_path.c_str());
    if (!m) return false;
    bool ok = load_sym(m, "FPDF_InitLibrary", g_pdf.InitLibrary) &&
              load_sym(m, "FPDF_LoadDocument", g_pdf.LoadDocument) &&
              load_sym(m, "FPDF_CloseDocument", g_pdf.CloseDocument) &&
              load_sym(m, "FPDF_GetPageCount", g_pdf.GetPageCount) &&
              load_sym(m, "FPDF_LoadPage", g_pdf.LoadPage) &&
              load_sym(m, "FPDF_ClosePage", g_pdf.ClosePage) &&
              load_sym(m, "FPDF_GetPageWidth", g_pdf.GetPageWidth) &&
              load_sym(m, "FPDF_GetPageHeight", g_pdf.GetPageHeight) &&
              load_sym(m, "FPDFBitmap_Create", g_pdf.BitmapCreate) &&
              load_sym(m, "FPDFBitmap_FillRect", g_pdf.BitmapFillRect) &&
              load_sym(m, "FPDF_RenderPageBitmap", g_pdf.RenderPageBitmap) &&
              load_sym(m, "FPDFBitmap_GetBuffer", g_pdf.BitmapGetBuffer) &&
              load_sym(m, "FPDFBitmap_GetStride", g_pdf.BitmapGetStride) &&
              load_sym(m, "FPDFBitmap_Destroy", g_pdf.BitmapDestroy);
    if (!ok) {
        FreeLibrary(m);
        g_pdf = {};
        return false;
    }
    g_pdf.mod = m;
    g_pdf.InitLibrary();
    return true;
}

int inspect_pdf(const std::string& path) {
    std::lock_guard<std::mutex> lk(g_pdf_mu);
    if (!g_pdf.mod) throw std::runtime_error("PDFium runtime not loaded (pdfium.dll missing)");
    FPDF_DOCUMENT doc = g_pdf.LoadDocument(path.c_str(), nullptr);
    if (!doc) throw std::runtime_error("Could not open PDF (invalid or password-protected)");
    int count = g_pdf.GetPageCount(doc);
    g_pdf.CloseDocument(doc);
    if (count <= 0) throw std::runtime_error("PDF contains no pages");
    return count;
}

ImageBGR render_pdf_page(const std::string& path, int page_index) {
    std::lock_guard<std::mutex> lk(g_pdf_mu);
    if (!g_pdf.mod) throw std::runtime_error("PDFium runtime not loaded");
    FPDF_DOCUMENT doc = g_pdf.LoadDocument(path.c_str(), nullptr);
    if (!doc) throw std::runtime_error("Could not open PDF");
    int count = g_pdf.GetPageCount(doc);
    if (page_index < 0 || page_index >= count) {
        g_pdf.CloseDocument(doc);
        throw std::runtime_error("PDF page index out of range");
    }
    FPDF_PAGE page = g_pdf.LoadPage(doc, page_index);
    if (!page) {
        g_pdf.CloseDocument(doc);
        throw std::runtime_error("Failed to load PDF page");
    }
    double pw = std::max(1.0, g_pdf.GetPageWidth(page));
    double ph = std::max(1.0, g_pdf.GetPageHeight(page));
    double scale = std::clamp(1850.0 / std::max(pw, ph), 1.0, 3.0);
    int w = static_cast<int>(std::round(pw * scale));
    int h = static_cast<int>(std::round(ph * scale));

    FPDF_BITMAP bmp = g_pdf.BitmapCreate(w, h, 0);
    g_pdf.BitmapFillRect(bmp, 0, 0, w, h, 0xFFFFFFFF);
    g_pdf.RenderPageBitmap(bmp, page, 0, 0, w, h, 0, FPDF_ANNOT);

    const auto* src = static_cast<const uint8_t*>(g_pdf.BitmapGetBuffer(bmp));
    int stride = g_pdf.BitmapGetStride(bmp);
    ImageBGR out;
    out.width = w;
    out.height = h;
    out.data.resize(static_cast<size_t>(w) * h * 3);
    for (int y = 0; y < h; ++y) {
        const uint8_t* srow = src + y * stride;
        uint8_t* drow = out.row(y);
        for (int x = 0; x < w; ++x) {
            drow[x * 3 + 0] = srow[x * 4 + 0];
            drow[x * 3 + 1] = srow[x * 4 + 1];
            drow[x * 3 + 2] = srow[x * 4 + 2];
        }
    }
    g_pdf.BitmapDestroy(bmp);
    g_pdf.ClosePage(page);
    g_pdf.CloseDocument(doc);
    return out;
}
#else
bool init_pdfium(const std::string& /*dll_path*/) {
    return static_cast<bool>(platform_hooks().pdf_page_count) && static_cast<bool>(platform_hooks().pdf_render_bgr);
}

int inspect_pdf(const std::string& path) {
    if (!platform_hooks().pdf_page_count) throw std::runtime_error("PDF renderer not initialized");
    int count = platform_hooks().pdf_page_count(path);
    if (count <= 0) throw std::runtime_error("Could not open PDF (invalid or empty)");
    return count;
}

ImageBGR render_pdf_page(const std::string& path, int page_index) {
    if (!platform_hooks().pdf_render_bgr) throw std::runtime_error("PDF renderer not initialized");
    int w = 0, h = 0;
    auto bgr = platform_hooks().pdf_render_bgr(path, page_index, &w, &h);
    if (w <= 0 || h <= 0 || bgr.size() < static_cast<size_t>(w) * h * 3) {
        throw std::runtime_error("Failed to render PDF page " + std::to_string(page_index + 1));
    }
    ImageBGR out;
    out.width = w;
    out.height = h;
    out.data = std::move(bgr);
    return out;
}
#endif

std::string slugify_series(const std::string& title, const std::string& fallback) {
    std::string s;
    bool prev_us = false;
    for (char c : title) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '-') {
            s.push_back(c);
            prev_us = false;
        } else if (!prev_us && !s.empty()) {
            s.push_back('_');
            prev_us = true;
        }
        if (s.size() >= 48) break;
    }
    while (!s.empty() && (s.back() == '_' || s.back() == '-')) s.pop_back();
    return s.empty() ? fallback : s;
}

}  // namespace koma
