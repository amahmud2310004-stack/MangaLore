#include "image.hpp"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wincodec.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>
#include <fstream>
#include <stdexcept>

#include <webp/decode.h>

#ifndef _WIN32
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_SIMD
#include "../third_party/stb_image.h"
#endif

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "../third_party/stb_image_write.h"

#include "paths.hpp"

namespace koma {

#ifdef _WIN32
namespace {

struct ComInit {
    ComInit() { CoInitializeEx(nullptr, COINIT_MULTITHREADED); }
};

void ensure_com() {
    thread_local ComInit init;
}

template <typename T>
struct ComPtr {
    T* ptr = nullptr;
    ~ComPtr() {
        if (ptr) ptr->Release();
    }
    T** put() { return &ptr; }
    T* operator->() const { return ptr; }
    explicit operator bool() const { return ptr != nullptr; }
};

}  // namespace
#endif

namespace {

/** Built-in WebP decoder (libwebp, CPU-feature dispatched): works on every PC even without the Windows WebP codec. */
bool try_decode_webp(const uint8_t* bytes, size_t len, ImageBGR& out) {
    if (len < 12 || std::memcmp(bytes, "RIFF", 4) != 0 || std::memcmp(bytes + 8, "WEBP", 4) != 0) return false;
    int w = 0, h = 0;
    if (!WebPGetInfo(bytes, len, &w, &h) || w <= 0 || h <= 0 || w > 20000 || h > 20000) return false;
    uint8_t* bgra = WebPDecodeBGRA(bytes, len, &w, &h);
    if (!bgra) return false;  // e.g. animated WebP -> let WIC try
    out.width = w;
    out.height = h;
    out.data.resize(static_cast<size_t>(w) * h * 3);
    const size_t n = static_cast<size_t>(w) * h;
    for (size_t i = 0; i < n; ++i) {
        const uint8_t a = bgra[i * 4 + 3];
        for (int c = 0; c < 3; ++c) {
            const int v = bgra[i * 4 + c];
            out.data[i * 3 + c] = (a == 255) ? static_cast<uint8_t>(v) : static_cast<uint8_t>((v * a + 255 * (255 - a)) / 255);
        }
    }
    WebPFree(bgra);
    return true;
}

}  // namespace

ImageBGR decode_image_memory(const uint8_t* bytes, size_t len) {
    if (!bytes || len == 0) throw std::runtime_error("empty image buffer");
    {
        ImageBGR webp;
        if (try_decode_webp(bytes, len, webp)) return webp;
    }
#ifdef _WIN32
    ensure_com();

    ComPtr<IWICImagingFactory> factory;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.put()));
    if (FAILED(hr)) throw std::runtime_error("WIC factory init failed");

    ComPtr<IWICStream> stream;
    hr = factory->CreateStream(stream.put());
    if (FAILED(hr)) throw std::runtime_error("WIC CreateStream failed");

    hr = stream->InitializeFromMemory(const_cast<BYTE*>(bytes), static_cast<DWORD>(len));
    if (FAILED(hr)) throw std::runtime_error("WIC InitializeFromMemory failed");

    ComPtr<IWICBitmapDecoder> decoder;
    hr = factory->CreateDecoderFromStream(stream.ptr, nullptr, WICDecodeMetadataCacheOnDemand, decoder.put());
    if (FAILED(hr)) throw std::runtime_error("Unsupported or corrupt image format (PNG/JPG/WebP expected)");

    ComPtr<IWICBitmapFrameDecode> frame;
    hr = decoder->GetFrame(0, frame.put());
    if (FAILED(hr)) throw std::runtime_error("WIC GetFrame failed");

    UINT w = 0, h = 0;
    frame->GetSize(&w, &h);
    if (w == 0 || h == 0 || w > 20000 || h > 20000) throw std::runtime_error("Invalid image dimensions");

    // Convert to 32bpp PBGRA so alpha composites cleanly over white paper
    ComPtr<IWICFormatConverter> conv;
    hr = factory->CreateFormatConverter(conv.put());
    if (FAILED(hr)) throw std::runtime_error("WIC CreateFormatConverter failed");
    hr = conv->Initialize(frame.ptr, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                          WICBitmapPaletteTypeCustom);
    if (FAILED(hr)) throw std::runtime_error("WIC pixel conversion failed");

    std::vector<uint8_t> bgra(static_cast<size_t>(w) * h * 4);
    hr = conv->CopyPixels(nullptr, w * 4, static_cast<UINT>(bgra.size()), bgra.data());
    if (FAILED(hr)) throw std::runtime_error("WIC CopyPixels failed");

    ImageBGR out;
    out.width = static_cast<int>(w);
    out.height = static_cast<int>(h);
    out.data.resize(static_cast<size_t>(w) * h * 3);

    const size_t px_count = static_cast<size_t>(w) * h;
    for (size_t i = 0; i < px_count; ++i) {
        const uint8_t b = bgra[i * 4 + 0];
        const uint8_t g = bgra[i * 4 + 1];
        const uint8_t r = bgra[i * 4 + 2];
        const uint8_t a = bgra[i * 4 + 3];
        if (a == 255) {
            out.data[i * 3 + 0] = b;
            out.data[i * 3 + 1] = g;
            out.data[i * 3 + 2] = r;
        } else {
            const int inv = 255 - a;
            out.data[i * 3 + 0] = static_cast<uint8_t>((b * a + 255 * inv) / 255);
            out.data[i * 3 + 1] = static_cast<uint8_t>((g * a + 255 * inv) / 255);
            out.data[i * 3 + 2] = static_cast<uint8_t>((r * a + 255 * inv) / 255);
        }
    }
    return out;
#else
    int w = 0, h = 0, comp = 0;
    uint8_t* rgba = stbi_load_from_memory(bytes, static_cast<int>(len), &w, &h, &comp, 4);
    if (!rgba || w <= 0 || h <= 0 || w > 20000 || h > 20000) {
        if (rgba) stbi_image_free(rgba);
        throw std::runtime_error("Unsupported or corrupt image format (PNG/JPG/WebP expected)");
    }
    ImageBGR out;
    out.width = w;
    out.height = h;
    out.data.resize(static_cast<size_t>(w) * h * 3);
    const size_t px_count = static_cast<size_t>(w) * h;
    for (size_t i = 0; i < px_count; ++i) {
        const uint8_t r = rgba[i * 4 + 0];
        const uint8_t g = rgba[i * 4 + 1];
        const uint8_t b = rgba[i * 4 + 2];
        const uint8_t a = rgba[i * 4 + 3];
        if (a == 255) {
            out.data[i * 3 + 0] = b;
            out.data[i * 3 + 1] = g;
            out.data[i * 3 + 2] = r;
        } else {
            const int inv = 255 - a;
            out.data[i * 3 + 0] = static_cast<uint8_t>((b * a + 255 * inv) / 255);
            out.data[i * 3 + 1] = static_cast<uint8_t>((g * a + 255 * inv) / 255);
            out.data[i * 3 + 2] = static_cast<uint8_t>((r * a + 255 * inv) / 255);
        }
    }
    stbi_image_free(rgba);
    return out;
#endif
}

ImageBGR decode_image_file(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("Could not open image file: " + path);
    std::vector<uint8_t> buf((std::istreambuf_iterator<char>(f)), {});
    return decode_image_memory(buf.data(), buf.size());
}

static std::vector<uint8_t> bgr_to_rgb(const ImageBGR& img) {
    std::vector<uint8_t> rgb(img.data.size());
    const size_t n = static_cast<size_t>(img.width) * img.height;
    for (size_t i = 0; i < n; ++i) {
        rgb[i * 3 + 0] = img.data[i * 3 + 2];
        rgb[i * 3 + 1] = img.data[i * 3 + 1];
        rgb[i * 3 + 2] = img.data[i * 3 + 0];
    }
    return rgb;
}

bool save_jpeg(const ImageBGR& img, const std::string& path, int quality) {
    if (img.empty()) return false;
    auto rgb = bgr_to_rgb(img);
    return stbi_write_jpg(path.c_str(), img.width, img.height, 3, rgb.data(), quality) != 0;
}

std::vector<uint8_t> encode_jpeg_memory(const ImageBGR& img, int quality) {
    std::vector<uint8_t> out;
    if (img.empty()) return out;
    auto rgb = bgr_to_rgb(img);
    auto cb = [](void* ctx, void* data, int size) {
        auto* vec = static_cast<std::vector<uint8_t>*>(ctx);
        const auto* p = static_cast<const uint8_t*>(data);
        vec->insert(vec->end(), p, p + size);
    };
    stbi_write_jpg_to_func(cb, &out, img.width, img.height, 3, rgb.data(), quality);
    return out;
}

ImageGray to_gray(const ImageBGR& img) {
    ImageGray g;
    g.width = img.width;
    g.height = img.height;
    g.data.resize(static_cast<size_t>(img.width) * img.height);
    const size_t n = g.data.size();
    for (size_t i = 0; i < n; ++i) {
        // Rec.601 integer approximation: 0.114*B + 0.587*G + 0.299*R
        const int b = img.data[i * 3 + 0];
        const int gr = img.data[i * 3 + 1];
        const int r = img.data[i * 3 + 2];
        g.data[i] = static_cast<uint8_t>((29 * b + 150 * gr + 77 * r) >> 8);
    }
    return g;
}

ImageBGR crop_bgr(const ImageBGR& img, int x1, int y1, int x2, int y2) {
    x1 = std::clamp(x1, 0, img.width);
    y1 = std::clamp(y1, 0, img.height);
    x2 = std::clamp(x2, x1, img.width);
    y2 = std::clamp(y2, y1, img.height);
    ImageBGR out;
    out.width = x2 - x1;
    out.height = y2 - y1;
    if (out.width <= 0 || out.height <= 0) return out;
    out.data.resize(static_cast<size_t>(out.width) * out.height * 3);
    for (int y = 0; y < out.height; ++y) {
        std::memcpy(out.row(y), img.row(y1 + y) + x1 * 3, static_cast<size_t>(out.width) * 3);
    }
    return out;
}

ImageBGR resize_bgr_bilinear(const ImageBGR& img, int dst_w, int dst_h) {
    if (img.empty() || dst_w <= 0 || dst_h <= 0) return {};
    if (dst_w == img.width && dst_h == img.height) return img;
    ImageBGR out;
    out.width = dst_w;
    out.height = dst_h;
    out.data.resize(static_cast<size_t>(dst_w) * dst_h * 3);

    const float sx = static_cast<float>(img.width) / dst_w;
    const float sy = static_cast<float>(img.height) / dst_h;

    for (int y = 0; y < dst_h; ++y) {
        const float fy = (y + 0.5f) * sy - 0.5f;
        const int y0 = std::clamp(static_cast<int>(std::floor(fy)), 0, img.height - 1);
        const int y1 = std::min(y0 + 1, img.height - 1);
        const float wy = std::clamp(fy - y0, 0.0f, 1.0f);
        const uint8_t* r0 = img.row(y0);
        const uint8_t* r1 = img.row(y1);
        uint8_t* dst = out.row(y);
        for (int x = 0; x < dst_w; ++x) {
            const float fx = (x + 0.5f) * sx - 0.5f;
            const int x0 = std::clamp(static_cast<int>(std::floor(fx)), 0, img.width - 1);
            const int x1 = std::min(x0 + 1, img.width - 1);
            const float wx = std::clamp(fx - x0, 0.0f, 1.0f);
            const float w00 = (1.0f - wx) * (1.0f - wy);
            const float w10 = wx * (1.0f - wy);
            const float w01 = (1.0f - wx) * wy;
            const float w11 = wx * wy;
            for (int c = 0; c < 3; ++c) {
                const float v = r0[x0 * 3 + c] * w00 + r0[x1 * 3 + c] * w10 +
                                r1[x0 * 3 + c] * w01 + r1[x1 * 3 + c] * w11;
                dst[x * 3 + c] = static_cast<uint8_t>(std::clamp(static_cast<int>(v + 0.5f), 0, 255));
            }
        }
    }
    return out;
}

ImageBGR resize_bgr_area(const ImageBGR& img, int dst_w, int dst_h) {
    if (dst_w >= img.width || dst_h >= img.height) {
        return resize_bgr_bilinear(img, dst_w, dst_h);
    }
    ImageBGR out;
    out.width = dst_w;
    out.height = dst_h;
    out.data.resize(static_cast<size_t>(dst_w) * dst_h * 3);

    const float sx = static_cast<float>(img.width) / dst_w;
    const float sy = static_cast<float>(img.height) / dst_h;
    for (int y = 0; y < dst_h; ++y) {
        const int y0 = static_cast<int>(y * sy);
        const int y1 = std::max(y0 + 1, std::min(img.height, static_cast<int>(std::ceil((y + 1) * sy))));
        uint8_t* dst = out.row(y);
        for (int x = 0; x < dst_w; ++x) {
            const int x0 = static_cast<int>(x * sx);
            const int x1 = std::max(x0 + 1, std::min(img.width, static_cast<int>(std::ceil((x + 1) * sx))));
            int sb = 0, sg = 0, sr = 0, cnt = 0;
            for (int yy = y0; yy < y1; ++yy) {
                const uint8_t* row = img.row(yy);
                for (int xx = x0; xx < x1; ++xx) {
                    sb += row[xx * 3 + 0];
                    sg += row[xx * 3 + 1];
                    sr += row[xx * 3 + 2];
                    ++cnt;
                }
            }
            dst[x * 3 + 0] = static_cast<uint8_t>(sb / cnt);
            dst[x * 3 + 1] = static_cast<uint8_t>(sg / cnt);
            dst[x * 3 + 2] = static_cast<uint8_t>(sr / cnt);
        }
    }
    return out;
}

static void fill_rect(ImageBGR& img, int x1, int y1, int x2, int y2, uint8_t b, uint8_t g, uint8_t r) {
    x1 = std::clamp(x1, 0, img.width);
    y1 = std::clamp(y1, 0, img.height);
    x2 = std::clamp(x2, 0, img.width);
    y2 = std::clamp(y2, 0, img.height);
    for (int y = y1; y < y2; ++y) {
        uint8_t* row = img.row(y);
        for (int x = x1; x < x2; ++x) {
            row[x * 3 + 0] = b;
            row[x * 3 + 1] = g;
            row[x * 3 + 2] = r;
        }
    }
}

static void draw_rect_border(ImageBGR& img, int x1, int y1, int x2, int y2, int t) {
    fill_rect(img, x1, y1, x2, y1 + t, 12, 12, 12);
    fill_rect(img, x1, y2 - t, x2, y2, 12, 12, 12);
    fill_rect(img, x1, y1, x1 + t, y2, 12, 12, 12);
    fill_rect(img, x2 - t, y1, x2, y2, 12, 12, 12);
}

ImageBGR make_demo_manga_page() {
    // Prefer pre-rendered rich sample if present beside the app/repo, else synthesize 6 crisp panels
    fs::path sample = find_resource({"samples/sample_page_rtl.png", "../samples/sample_page_rtl.png",
                                     "../../samples/sample_page_rtl.png"});
    if (!sample.empty()) {
        try {
            return decode_image_file(sample.string());
        } catch (...) {
        }
    }
    ImageBGR img;
    img.width = 1000;
    img.height = 1500;
    img.data.assign(static_cast<size_t>(img.width) * img.height * 3, 255);
    const int boxes[6][4] = {
        {40, 40, 960, 400},    {510, 430, 960, 800}, {40, 430, 490, 800},
        {600, 830, 960, 1460}, {40, 830, 570, 1130}, {40, 1160, 570, 1460},
    };
    for (int i = 0; i < 6; ++i) {
        fill_rect(img, boxes[i][0], boxes[i][1], boxes[i][2], boxes[i][3], 235, 235, 238);
        draw_rect_border(img, boxes[i][0], boxes[i][1], boxes[i][2], boxes[i][3], 5);
    }
    return img;
}

ImageBGR make_demo_manga_spread() {
    fs::path sample = find_resource({"samples/sample_spread_rtl.png", "../samples/sample_spread_rtl.png",
                                     "../../samples/sample_spread_rtl.png"});
    if (!sample.empty()) {
        try {
            return decode_image_file(sample.string());
        } catch (...) {
        }
    }
    auto p = make_demo_manga_page();
    ImageBGR out;
    out.width = p.width * 2;
    out.height = p.height;
    out.data.resize(static_cast<size_t>(out.width) * out.height * 3);
    for (int y = 0; y < out.height; ++y) {
        std::memcpy(out.row(y), p.row(y), static_cast<size_t>(p.width) * 3);
        std::memcpy(out.row(y) + p.width * 3, p.row(y), static_cast<size_t>(p.width) * 3);
    }
    return out;
}

}  // namespace koma
