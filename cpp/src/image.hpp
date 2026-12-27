#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace koma {

/** Compact contiguous 3-channel BGR image (matches Windows WIC / ONNX BGR layout). */
struct ImageBGR {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> data;  // size = width * height * 3 (B, G, R)

    bool empty() const { return width <= 0 || height <= 0 || data.empty(); }
    const uint8_t* row(int y) const { return data.data() + static_cast<size_t>(y) * width * 3; }
    uint8_t* row(int y) { return data.data() + static_cast<size_t>(y) * width * 3; }
};

/** Compact contiguous 1-channel grayscale image. */
struct ImageGray {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> data;  // size = width * height

    bool empty() const { return width <= 0 || height <= 0 || data.empty(); }
    const uint8_t* row(int y) const { return data.data() + static_cast<size_t>(y) * width; }
    uint8_t* row(int y) { return data.data() + static_cast<size_t>(y) * width; }
};

/** Decode PNG, JPG, WebP, BMP, TIFF from memory via native Windows WIC (alpha flattened on white). */
ImageBGR decode_image_memory(const uint8_t* bytes, size_t len);
ImageBGR decode_image_file(const std::string& path);

/** Encode BGR image as JPEG (quality 1..100) using stb_image_write. */
bool save_jpeg(const ImageBGR& img, const std::string& path, int quality = 92);
std::vector<uint8_t> encode_jpeg_memory(const ImageBGR& img, int quality = 90);

ImageGray to_gray(const ImageBGR& img);
ImageBGR crop_bgr(const ImageBGR& img, int x1, int y1, int x2, int y2);
ImageBGR resize_bgr_bilinear(const ImageBGR& img, int dst_w, int dst_h);
ImageBGR resize_bgr_area(const ImageBGR& img, int dst_w, int dst_h);
ImageBGR make_demo_manga_page();
ImageBGR make_demo_manga_spread();

}  // namespace koma
