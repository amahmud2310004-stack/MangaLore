#pragma once

#include <string>
#include <vector>

#include "image.hpp"
#include "models.hpp"

namespace koma {

struct DetectedBox {
    float x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    float confidence = 1.0f;
    std::string side = "single";

    float w() const { return x2 - x1; }
    float h() const { return y2 - y1; }
    float area() const { return std::max(0.0f, w()) * std::max(0.0f, h()); }
};

struct PanelLayout {
    int width = 0;
    int height = 0;
    bool is_spread = false;
    std::string detector = "cpp_native";
    std::vector<DetectedBox> boxes;
};

/** Recursive XY-Cut reading-order sorting (RTL for manga, LTR for comics, slanted fallback). */
std::vector<DetectedBox> xy_cut_order(const std::vector<DetectedBox>& boxes, const std::string& direction = "rtl");

/** Pure C++20 native panel detector (~15-25ms per page, zero OpenCV dependency). */
PanelLayout detect_and_order_panels(const ImageBGR& img, const std::string& direction = "rtl",
                                    float min_area_ratio = 0.015f, float spread_aspect = 1.15f);

/** Detect, sort, crop with 3% clamped padding, save JPEGs, and return API Panel models. */
PanelLayout run_panel_pipeline(const ImageBGR& img, const std::string& direction, const std::string& out_dir,
                               const std::string& url_prefix, std::vector<Panel>& out_panels,
                               float pad_ratio = 0.03f, float min_area_ratio = 0.015f);

}  // namespace koma
