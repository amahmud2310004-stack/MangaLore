#include "panel_detector.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <numeric>
#include <optional>
#include <unordered_map>

namespace koma {

namespace {

struct RectI {
    int x1, y1, x2, y2;
    int w() const { return x2 - x1; }
    int h() const { return y2 - y1; }
    int area() const { return std::max(0, w()) * std::max(0, h()); }
};

float box_inter(const DetectedBox& a, const DetectedBox& b) {
    float iw = std::min(a.x2, b.x2) - std::max(a.x1, b.x1);
    float ih = std::min(a.y2, b.y2) - std::max(a.y1, b.y1);
    return std::max(0.0f, iw) * std::max(0.0f, ih);
}

/** O(W*H) integral-image adaptive mean threshold + dark threshold + 2x2 open despeckle. */
std::vector<uint8_t> build_ink_mask(const ImageGray& src) {
    const int w = src.width, h = src.height;
    std::vector<uint8_t> gray = src.data;

    // Invert dark-gutter flashback pages so gutters become white paper
    std::vector<uint8_t> border;
    border.reserve((w + h) * 8);
    for (int y = 0; y < std::min(4, h); ++y)
        for (int x = 0; x < w; ++x) border.push_back(gray[y * w + x]);
    for (int y = std::max(0, h - 4); y < h; ++y)
        for (int x = 0; x < w; ++x) border.push_back(gray[y * w + x]);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < std::min(4, w); ++x) border.push_back(gray[y * w + x]);
        for (int x = std::max(0, w - 4); x < w; ++x) border.push_back(gray[y * w + x]);
    }
    if (!border.empty()) {
        std::nth_element(border.begin(), border.begin() + border.size() / 2, border.end());
        if (border[border.size() / 2] < 90) {
            for (auto& v : gray) v = static_cast<uint8_t>(255 - v);
        }
    }

    // Fast 3x3 box blur + 95th percentile paper luminance via histogram (O(N), zero sort!)
    std::vector<uint8_t> blur(static_cast<size_t>(w) * h);
    int hist[256] = {};
    for (int y = 0; y < h; ++y) {
        int ym = std::max(0, y - 1), yp = std::min(h - 1, y + 1);
        for (int x = 0; x < w; ++x) {
            int xm = std::max(0, x - 1), xp = std::min(w - 1, x + 1);
            int s = gray[ym * w + xm] + gray[ym * w + x] + gray[ym * w + xp] +
                    gray[y * w + xm] + gray[y * w + x] + gray[y * w + xp] +
                    gray[yp * w + xm] + gray[yp * w + x] + gray[yp * w + xp];
            uint8_t v = static_cast<uint8_t>(s / 9);
            blur[y * w + x] = v;
            hist[v]++;
        }
    }
    int p95_target = static_cast<int>(0.95 * w * h);
    int acc = 0, paper = 250;
    for (int v = 0; v < 256; ++v) {
        acc += hist[v];
        if (acc >= p95_target) {
            paper = v;
            break;
        }
    }
    const int dark_thresh = std::clamp(paper - 30, 60, 225);

    // 2D integral image for O(1) adaptive local mean
    const int iw = w + 1;
    std::vector<uint32_t> sat(static_cast<size_t>(iw) * (h + 1), 0);
    for (int y = 0; y < h; ++y) {
        uint32_t row_sum = 0;
        for (int x = 0; x < w; ++x) {
            row_sum += blur[y * w + x];
            sat[(y + 1) * iw + (x + 1)] = sat[y * iw + (x + 1)] + row_sum;
        }
    }

    const int rad = std::max(7, std::min(w, h) / 50);
    std::vector<uint8_t> raw(static_cast<size_t>(w) * h, 0);
    for (int y = 0; y < h; ++y) {
        int y0 = std::max(0, y - rad), y1 = std::min(h, y + rad + 1);
        for (int x = 0; x < w; ++x) {
            int x0 = std::max(0, x - rad), x1 = std::min(w, x + rad + 1);
            uint32_t sum = sat[y1 * iw + x1] - sat[y0 * iw + x1] - sat[y1 * iw + x0] + sat[y0 * iw + x0];
            int mean = static_cast<int>(sum / static_cast<uint32_t>((y1 - y0) * (x1 - x0)));
            uint8_t val = blur[y * w + x];
            if (val < dark_thresh || val < mean - 8) raw[y * w + x] = 1;
        }
    }

    // 2x2 morphological open (erode then dilate) to drop isolated scan specks
    std::vector<uint8_t> er(raw.size(), 0), mask(raw.size(), 0);
    for (int y = 0; y + 1 < h; ++y)
        for (int x = 0; x + 1 < w; ++x)
            if (raw[y * w + x] && raw[y * w + x + 1] && raw[(y + 1) * w + x] && raw[(y + 1) * w + x + 1])
                er[y * w + x] = 1;
    for (int y = 0; y + 1 < h; ++y)
        for (int x = 0; x + 1 < w; ++x)
            if (er[y * w + x]) {
                mask[y * w + x] = mask[y * w + x + 1] = mask[(y + 1) * w + x] = mask[(y + 1) * w + x + 1] = 1;
            }
    return mask;
}

/** Separable O(W*H) binary morphological closing with square radius r. */
std::vector<uint8_t> morph_close(const std::vector<uint8_t>& src, int w, int h, int r) {
    auto pass = [&](const std::vector<uint8_t>& in, bool dilate) {
        std::vector<uint8_t> tmp(in.size(), 0), out(in.size(), 0);
        // Horizontal
        for (int y = 0; y < h; ++y) {
            int count = 0;
            for (int x = 0; x < std::min(w, r); ++x) count += in[y * w + x];
            for (int x = 0; x < w; ++x) {
                if (x + r < w) count += in[y * w + x + r];
                if (x - r - 1 >= 0) count -= in[y * w + x - r - 1];
                int span = std::min(w, x + r + 1) - std::max(0, x - r);
                tmp[y * w + x] = dilate ? (count > 0 ? 1 : 0) : (count == span ? 1 : 0);
            }
        }
        // Vertical
        for (int x = 0; x < w; ++x) {
            int count = 0;
            for (int y = 0; y < std::min(h, r); ++y) count += tmp[y * w + x];
            for (int y = 0; y < h; ++y) {
                if (y + r < h) count += tmp[(y + r) * w + x];
                if (y - r - 1 >= 0) count -= tmp[(y - r - 1) * w + x];
                int span = std::min(h, y + r + 1) - std::max(0, y - r);
                out[y * w + x] = dilate ? (count > 0 ? 1 : 0) : (count == span ? 1 : 0);
            }
        }
        return out;
    };
    return pass(pass(src, true), false);
}

/** Fast 4-connected component bounding boxes (external ink blobs — never interior white holes). */
std::vector<RectI> find_blob_rects(const std::vector<uint8_t>& ink, int w, int h, float min_area) {
    int r = std::max(1, static_cast<int>(std::round(std::min(w, h) * 0.002)));
    auto closed = morph_close(ink, w, h, r);

    // Strip solid black outer scanner frame if present on all 4 edges
    int edge = std::max(4, static_cast<int>(std::round(std::min(w, h) * 0.015)));
    auto mean_strip = [&](int x0, int y0, int x1, int y1) {
        int s = 0, c = 0;
        for (int y = y0; y < y1; ++y)
            for (int x = x0; x < x1; ++x) { s += closed[y * w + x]; ++c; }
        return c > 0 ? static_cast<float>(s) / c : 0.0f;
    };
    if (mean_strip(0, 0, w, edge) > 0.65f && mean_strip(0, h - edge, w, h) > 0.65f &&
        mean_strip(0, 0, edge, h) > 0.65f && mean_strip(w - edge, 0, w, h) > 0.65f) {
        for (int y = 0; y < edge; ++y)
            for (int x = 0; x < w; ++x) closed[y * w + x] = closed[(h - 1 - y) * w + x] = 0;
        for (int y = 0; y < h; ++y)
            for (int x = 0; x < edge; ++x) closed[y * w + x] = closed[y * w + (w - 1 - x)] = 0;
    }

    std::vector<int> labels(static_cast<size_t>(w) * h, 0);
    std::vector<int> parent(1, 0);
    auto find = [&](int x) {
        while (parent[x] != x) { parent[x] = parent[parent[x]]; x = parent[x]; }
        return x;
    };
    auto unite = [&](int a, int b) {
        a = find(a); b = find(b);
        if (a != b) parent[std::max(a, b)] = std::min(a, b);
    };

    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (!closed[y * w + x]) continue;
            int up = (y > 0) ? labels[(y - 1) * w + x] : 0;
            int lf = (x > 0) ? labels[y * w + x - 1] : 0;
            if (!up && !lf) {
                int id = static_cast<int>(parent.size());
                parent.push_back(id);
                labels[y * w + x] = id;
            } else if (up && !lf) {
                labels[y * w + x] = up;
            } else if (!up && lf) {
                labels[y * w + x] = lf;
            } else {
                labels[y * w + x] = std::min(up, lf);
                if (up != lf) unite(up, lf);
            }
        }
    }

    struct Acc { int x1 = 1e9, y1 = 1e9, x2 = 0, y2 = 0, pixels = 0; };
    std::unordered_map<int, Acc> stats;
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int lb = labels[y * w + x];
            if (!lb) continue;
            int root = find(lb);
            auto& a = stats[root];
            a.x1 = std::min(a.x1, x);
            a.y1 = std::min(a.y1, y);
            a.x2 = std::max(a.x2, x + 1);
            a.y2 = std::max(a.y2, y + 1);
            a.pixels++;
        }
    }

    const float page_area = static_cast<float>(w) * h;
    std::vector<RectI> out;
    for (const auto& [_, a] : stats) {
        int bw = a.x2 - a.x1, bh = a.y2 - a.y1;
        float area = static_cast<float>(bw) * bh;
        if (area < min_area || bw < 0.04f * w || bh < 0.04f * h) continue;
        // Reject ultra-sparse thin lines/text strips
        if (a.pixels < 0.035f * area && area < 0.4f * page_area) continue;
        out.push_back({a.x1, a.y1, a.x2, a.y2});
    }
    return out;
}

std::optional<std::pair<int, int>> find_gutter(const std::vector<uint8_t>& ink, int W, RectI rect, bool horiz,
                                               int min_len) {
    const int n = horiz ? rect.h() : rect.w();
    const int m = horiz ? rect.w() : rect.h();
    if (n < 3 * min_len || m < 8) return std::nullopt;

    const int e = std::max(2, static_cast<int>(m * 0.015f));
    std::vector<float> ratio(n, 0.0f);
    std::vector<uint8_t> strict(n, 0), relaxed(n, 0);

    for (int i = 0; i < n; ++i) {
        int sum = 0, end0 = 0, end1 = 0;
        for (int j = 0; j < m; ++j) {
            uint8_t v = horiz ? ink[(rect.y1 + i) * W + (rect.x1 + j)]
                              : ink[(rect.y1 + j) * W + (rect.x1 + i)];
            sum += v;
            if (j < e) end0 += v;
            if (j >= m - e) end1 += v;
        }
        float r = static_cast<float>(sum) / m;
        ratio[i] = r;
        bool ends_white = (static_cast<float>(end0) / e < 0.15f) && (static_cast<float>(end1) / e < 0.15f);
        strict[i] = (r <= 0.04f && ends_white) ? 1 : 0;
        relaxed[i] = (r <= 0.25f && ends_white) ? 1 : 0;
    }

    const int edge = std::max(2, static_cast<int>(n * 0.03f));
    const int look = std::max(3, min_len);
    std::optional<std::pair<int, int>> best;

    int i = 0;
    while (i < n) {
        if (!relaxed[i]) { ++i; continue; }
        int j = i;
        while (j < n && relaxed[j]) ++j;
        int len = j - i;
        if (i > edge && j < n - edge && len >= min_len) {
            int sc = 0;
            for (int k = i; k < j; ++k) sc += strict[k];
            bool clean = static_cast<float>(sc) / len >= 0.6f;
            float mb = 0.0f, ma = 0.0f;
            for (int k = std::max(0, i - look); k < i; ++k) mb = std::max(mb, ratio[k]);
            for (int k = j; k < std::min(n, j + look); ++k) ma = std::max(ma, ratio[k]);
            bool bordered = (mb >= 0.5f && ma >= 0.5f);
            if ((clean || bordered) && (!best || len > best->second - best->first)) {
                best = {i, j};
            }
        }
        i = j;
    }
    return best;
}

void split_by_gutters(const std::vector<uint8_t>& ink, int W, RectI rect, int min_gutter, float min_area, int depth,
                      std::vector<RectI>& out) {
    if (depth > 6 || rect.area() < 2.0f * min_area) {
        out.push_back(rect);
        return;
    }
    for (bool horiz : {true, false}) {
        auto cut = find_gutter(ink, W, rect, horiz, min_gutter);
        if (!cut) continue;
        RectI p0 = horiz ? RectI{rect.x1, rect.y1, rect.x2, rect.y1 + cut->first}
                         : RectI{rect.x1, rect.y1, rect.x1 + cut->first, rect.y2};
        RectI p1 = horiz ? RectI{rect.x1, rect.y1 + cut->second, rect.x2, rect.y2}
                         : RectI{rect.x1 + cut->second, rect.y1, rect.x2, rect.y2};
        if (p0.area() >= 0.5f * min_area && p1.area() >= 0.5f * min_area) {
            split_by_gutters(ink, W, p0, min_gutter, min_area, depth + 1, out);
            split_by_gutters(ink, W, p1, min_gutter, min_area, depth + 1, out);
            return;
        }
    }
    out.push_back(rect);
}

std::optional<RectI> tighten(const std::vector<uint8_t>& ink, int W, RectI r) {
    if (r.w() <= 0 || r.h() <= 0) return std::nullopt;
    int top = -1, bot = -1, left = -1, right = -1;
    for (int y = r.y1; y < r.y2; ++y) {
        int s = 0;
        for (int x = r.x1; x < r.x2; ++x) s += ink[y * W + x];
        if (static_cast<float>(s) / r.w() > 0.01f) {
            if (top < 0) top = y;
            bot = y + 1;
        }
    }
    if (top < 0) return std::nullopt;
    for (int x = r.x1; x < r.x2; ++x) {
        int s = 0;
        for (int y = top; y < bot; ++y) s += ink[y * W + x];
        if (static_cast<float>(s) / (bot - top) > 0.01f) {
            if (left < 0) left = x;
            right = x + 1;
        }
    }
    if (left < 0) return std::nullopt;
    return RectI{left, top, right, bot};
}

std::vector<DetectedBox> detect_single_canvas(const ImageBGR& img, float min_area_ratio) {
    const int W = img.width, H = img.height;
    const float scale = std::min(1.0f, 1600.0f / static_cast<float>(std::max(W, H)));
    ImageBGR work = (scale < 0.999f) ? resize_bgr_area(img, std::max(1, int(std::round(W * scale))),
                                                       std::max(1, int(std::round(H * scale))))
                                     : img;
    ImageGray gray = to_gray(work);
    const int w = gray.width, h = gray.height;
    const float min_area = min_area_ratio * static_cast<float>(w) * h;

    auto ink = build_ink_mask(gray);
    auto rects = find_blob_rects(ink, w, h, min_area);

    int min_gutter = std::max(2, static_cast<int>(std::round(std::min(w, h) * 0.0025f)));
    std::vector<RectI> split;
    for (const auto& r : rects) split_by_gutters(ink, w, r, min_gutter, min_area, 0, split);

    std::vector<DetectedBox> boxes;
    for (const auto& r : split) {
        auto t = tighten(ink, w, r);
        if (!t) continue;
        if (t->area() < min_area || t->w() < 0.04f * w || t->h() < 0.04f * h) continue;
        boxes.push_back({float(t->x1), float(t->y1), float(t->x2), float(t->y2), 1.0f, "single"});
    }

    // Deduplicate boxes >= 85% contained in a larger box
    std::sort(boxes.begin(), boxes.end(), [](const auto& a, const auto& b) { return a.area() > b.area(); });
    std::vector<DetectedBox> kept;
    for (const auto& b : boxes) {
        if (b.area() <= 0) continue;
        bool inside = false;
        for (const auto& k : kept) {
            if (box_inter(b, k) / b.area() >= 0.85f) { inside = true; break; }
        }
        if (!inside) kept.push_back(b);
    }

    if (kept.empty()) {
        auto t = tighten(ink, w, {0, 0, w, h}).value_or(RectI{0, 0, w, h});
        kept.push_back({float(t.x1), float(t.y1), float(t.x2), float(t.y2), 0.5f, "single"});
    }

    const float inv = 1.0f / scale;
    for (auto& b : kept) {
        b.x1 = std::clamp(b.x1 * inv, 0.0f, float(W));
        b.y1 = std::clamp(b.y1 * inv, 0.0f, float(H));
        b.x2 = std::clamp(b.x2 * inv, 0.0f, float(W));
        b.y2 = std::clamp(b.y2 * inv, 0.0f, float(H));
    }
    return kept;
}

std::vector<std::vector<DetectedBox>> group_along(std::vector<DetectedBox> items, bool by_y, float tol) {
    auto lo = [by_y](const DetectedBox& b) { return by_y ? b.y1 : b.x1; };
    auto hi = [by_y](const DetectedBox& b) { return by_y ? b.y2 : b.x2; };
    std::sort(items.begin(), items.end(), [&](const auto& a, const auto& b) { return lo(a) < lo(b); });

    std::vector<std::vector<DetectedBox>> groups{{items[0]}};
    float cur_hi = hi(items[0]);
    float cur_span = std::max(1.0f, hi(items[0]) - lo(items[0]));
    for (size_t i = 1; i < items.size(); ++i) {
        float b_span = std::max(1.0f, hi(items[i]) - lo(items[i]));
        float eff_tol = std::max(tol, 0.14f * std::min(cur_span, b_span));
        if (lo(items[i]) < cur_hi - eff_tol) {
            groups.back().push_back(items[i]);
            cur_hi = std::max(cur_hi, hi(items[i]));
            cur_span = std::max(cur_span, b_span);
        } else {
            groups.push_back({items[i]});
            cur_hi = hi(items[i]);
            cur_span = b_span;
        }
    }
    return groups;
}

}  // namespace

std::vector<DetectedBox> xy_cut_order(const std::vector<DetectedBox>& boxes, const std::string& direction) {
    if (boxes.size() <= 1) return boxes;
    float min_x = 1e9f, min_y = 1e9f, max_x = -1e9f, max_y = -1e9f, min_side = 1e9f;
    for (const auto& b : boxes) {
        min_x = std::min(min_x, b.x1);
        min_y = std::min(min_y, b.y1);
        max_x = std::max(max_x, b.x2);
        max_y = std::max(max_y, b.y2);
        min_side = std::min(min_side, std::min(b.w(), b.h()));
    }
    float ext_w = std::max(1.0f, max_x - min_x);
    float ext_h = std::max(1.0f, max_y - min_y);
    float tol_y = std::min(0.02f * ext_h, 0.25f * min_side);
    float tol_x = std::min(0.02f * ext_w, 0.25f * min_side);

    auto rows = group_along(boxes, true, tol_y);
    if (rows.size() > 1) {
        std::vector<DetectedBox> out;
        for (const auto& r : rows) {
            auto sub = xy_cut_order(r, direction);
            out.insert(out.end(), sub.begin(), sub.end());
        }
        return out;
    }

    auto cols = group_along(boxes, false, tol_x);
    if (cols.size() > 1) {
        if (direction == "rtl") std::reverse(cols.begin(), cols.end());
        std::vector<DetectedBox> out;
        for (const auto& c : cols) {
            auto sub = xy_cut_order(c, direction);
            out.insert(out.end(), sub.begin(), sub.end());
        }
        return out;
    }

    auto score = [&](const DetectedBox& b) {
        float dy = (b.y1 - min_y) / ext_h;
        float dx = (direction == "rtl") ? (max_x - b.x2) / ext_w : (b.x1 - min_x) / ext_w;
        return dy * 3.0f + dx;
    };
    size_t best_i = 0;
    float best_s = score(boxes[0]);
    for (size_t i = 1; i < boxes.size(); ++i) {
        float s = score(boxes[i]);
        if (s < best_s) { best_s = s; best_i = i; }
    }
    std::vector<DetectedBox> rest;
    rest.reserve(boxes.size() - 1);
    for (size_t i = 0; i < boxes.size(); ++i)
        if (i != best_i) rest.push_back(boxes[i]);
    auto tail = xy_cut_order(rest, direction);
    std::vector<DetectedBox> out{boxes[best_i]};
    out.insert(out.end(), tail.begin(), tail.end());
    return out;
}

PanelLayout detect_and_order_panels(const ImageBGR& img, const std::string& direction,
                                    float min_area_ratio, float spread_aspect) {
    PanelLayout lay;
    lay.width = img.width;
    lay.height = img.height;
    lay.detector = "cpp_native";
    lay.is_spread = (static_cast<float>(img.width) / std::max(1, img.height)) > spread_aspect;

    if (!lay.is_spread) {
        lay.boxes = xy_cut_order(detect_single_canvas(img, min_area_ratio), direction);
        return lay;
    }

    const float mid = img.width * 0.5f;
    const float margin = 0.03f * img.width;
    auto full = detect_single_canvas(img, min_area_ratio);
    bool has_spanning = false;
    for (auto& b : full) {
        if (b.x1 < mid - margin && b.x2 > mid + margin) {
            b.side = "center";
            has_spanning = true;
        } else {
            b.side = ((b.x1 + b.x2) * 0.5f > mid) ? "right" : "left";
        }
    }
    if (has_spanning) {
        lay.boxes = xy_cut_order(full, direction);
        return lay;
    }

    const int half_w = img.width / 2;
    struct Half { std::string side; int x0; int x1; };
    std::vector<Half> halves = {{"right", half_w, img.width}, {"left", 0, half_w}};
    if (direction == "ltr") std::reverse(halves.begin(), halves.end());

    for (const auto& hf : halves) {
        auto sub = crop_bgr(img, hf.x0, 0, hf.x1, img.height);
        auto hb = detect_single_canvas(sub, min_area_ratio);
        for (auto& b : hb) {
            b.x1 += hf.x0;
            b.x2 += hf.x0;
            b.side = hf.side;
        }
        auto ord = xy_cut_order(hb, direction);
        lay.boxes.insert(lay.boxes.end(), ord.begin(), ord.end());
    }
    return lay;
}

PanelLayout run_panel_pipeline(const ImageBGR& img, const std::string& direction, const std::string& out_dir,
                               const std::string& url_prefix, std::vector<Panel>& out_panels,
                               float pad_ratio, float min_area_ratio) {
    auto lay = detect_and_order_panels(img, direction, min_area_ratio);
    std::filesystem::create_directories(out_dir);
    out_panels.clear();

    const int W = lay.width, H = lay.height;
    const float px = pad_ratio * W, py = pad_ratio * H;

    for (size_t i = 0; i < lay.boxes.size(); ++i) {
        const auto& b = lay.boxes[i];
        int bx1 = static_cast<int>(std::round(b.x1));
        int by1 = static_cast<int>(std::round(b.y1));
        int bx2 = static_cast<int>(std::round(b.x2));
        int by2 = static_cast<int>(std::round(b.y2));

        int cx1 = std::max(0, static_cast<int>(std::floor(b.x1 - px)));
        int cy1 = std::max(0, static_cast<int>(std::floor(b.y1 - py)));
        int cx2 = std::min(W, static_cast<int>(std::ceil(b.x2 + px)));
        int cy2 = std::min(H, static_cast<int>(std::ceil(b.y2 + py)));

        char fname[32];
        std::snprintf(fname, sizeof(fname), "panel_%02d.jpg", static_cast<int>(i));
        auto crop = crop_bgr(img, cx1, cy1, cx2, cy2);
        save_jpeg(crop, (std::filesystem::path(out_dir) / fname).string(), 92);

        Panel p;
        p.index = static_cast<int>(i);
        p.bbox = {double(bx1) / W, double(by1) / H, double(bx2) / W, double(by2) / H};
        p.bbox_px = {bx1, by1, bx2, by2};
        p.crop_box_px = {cx1, cy1, cx2, cy2};
        p.crop_bbox = {double(cx1) / W, double(cy1) / H, double(cx2) / W, double(cy2) / H};
        p.side = b.side;
        p.confidence = b.confidence;
        p.crop_url = url_prefix + "/" + fname;
        out_panels.push_back(std::move(p));
    }
    return lay;
}

}  // namespace koma
