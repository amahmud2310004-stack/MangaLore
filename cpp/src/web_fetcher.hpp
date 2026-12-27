#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "image.hpp"

namespace koma {

struct WebChapterInfo {
    std::string title;
    std::string source_url;
    std::vector<std::string> image_urls;
};

/** Fetch raw bytes over HTTP/HTTPS via native Windows WinHTTP (in-memory, zero temp downloads). */
std::vector<uint8_t> http_get_bytes(const std::string& url, const std::string& referer = "",
                                    int* out_status = nullptr);

/** Resolve a web manga URL (direct image, MangaDex chapter API, or standard HTML image list)
 *  into an ordered list of streamable page image URLs without downloading archives to disk.
 */
WebChapterInfo resolve_web_chapter(const std::string& url);

/** Fetch and decode one remote manga page image directly in memory via WinHTTP + WIC. */
ImageBGR fetch_web_page_image(const std::string& image_url, const std::string& referer = "");

}  // namespace koma
