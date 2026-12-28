#include "panel_vision.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iostream>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

#include "ort_runtime.hpp"
#include "paths.hpp"
#include "sysinfo.hpp"

namespace koma {

namespace {

std::mutex g_vis_mu;
bool g_vis_attempted = false;
std::unique_ptr<OrtSessionHandle> g_vis_sess;
std::unordered_map<std::string, size_t> g_tag_index;
int g_input_size = 448;
bool g_nchw = false;

std::vector<std::string> parse_csv_line(const std::string& line) {
    std::vector<std::string> fields;
    std::string cur;
    bool in_quotes = false;
    for (size_t i = 0; i < line.size(); ++i) {
        char c = line[i];
        if (c == '"') {
            if (in_quotes && i + 1 < line.size() && line[i + 1] == '"') {
                cur.push_back('"');
                ++i;
            } else {
                in_quotes = !in_quotes;
            }
        } else if (c == ',' && !in_quotes) {
            fields.push_back(cur);
            cur.clear();
        } else if (c != '\r' && c != '\n') {
            cur.push_back(c);
        }
    }
    fields.push_back(cur);
    return fields;
}

std::string trim_copy(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

bool load_tags_csv(const fs::path& csv_path) {
    std::ifstream in(csv_path);
    if (!in) return false;
    std::string header_line;
    if (!std::getline(in, header_line)) return false;
    auto headers = parse_csv_line(header_line);
    int name_col = 1;
    for (size_t i = 0; i < headers.size(); ++i) {
        if (trim_copy(headers[i]) == "name") {
            name_col = static_cast<int>(i);
            break;
        }
    }
    g_tag_index.clear();
    std::string line;
    size_t idx = 0;
    while (std::getline(in, line)) {
        if (line.empty()) continue;
        auto cols = parse_csv_line(line);
        if (static_cast<int>(cols.size()) > name_col) {
            g_tag_index[trim_copy(cols[name_col])] = idx;
        }
        ++idx;
    }
    return !g_tag_index.empty();
}

}  // namespace

bool PanelVisualTraits::single_character() const {
    if (multi_score >= 0.48f && multi_score > solo_score) return false;
    if (male_score >= 0.45f && female_score >= 0.45f && std::abs(male_score - female_score) < 0.20f) return false;
    return true;
}

std::string PanelVisualTraits::archetype() const {
    if (gender == "female") {
        std::string base = "teenage girl";
        if (age_group == "child") base = "young girl";
        else if (age_group == "adult") base = "adult woman";
        else if (age_group == "elder") base = "elderly woman";
        return base + ", expressive and determined";
    }
    if (gender == "male") {
        std::string base = "teenage boy";
        if (age_group == "child") base = "young boy";
        else if (age_group == "adult") base = "adult man";
        else if (age_group == "elder") base = "elderly man";
        return base + ", energetic and intense";
    }
    return "dramatic anime speaker";
}

bool init_panel_vision() {
    std::lock_guard<std::mutex> lk(g_vis_mu);
    if (g_vis_sess) return true;
    if (g_vis_attempted) return false;
    g_vis_attempted = true;

    fs::path model_path = find_resource({
        "models/wd_vit_v3/model.int8.onnx",
        "models/wd_vit_v3/model.onnx",
        "backend/models/wd_vit_v3/model.int8.onnx",
        "backend/models/wd_vit_v3/model.onnx",
    });
    fs::path csv_path = find_resource({
        "models/wd_vit_v3/selected_tags.csv",
        "backend/models/wd_vit_v3/selected_tags.csv",
    });
    if (model_path.empty() || csv_path.empty()) {
        std::cerr << "[Vision] WD-ViT model or selected_tags.csv not found; visual gender hints disabled.\n";
        return false;
    }
    if (!load_tags_csv(csv_path)) {
        std::cerr << "[Vision] Failed to parse " << csv_path.string() << "\n";
        return false;
    }

    auto& ort = OrtRuntime::instance();
    if (!ort.init()) return false;
    const int threads = ort_threads(6);

    try {
        g_vis_sess = ort.create_session(model_path.string(), threads);
        if (!g_vis_sess) return false;

        // Inspect input tensor layout (NHWC [1, 448, 448, 3] vs NCHW [1, 3, 448, 448])
        OrtTypeInfo* tinfo = nullptr;
        ort.check(ort.api()->SessionGetInputTypeInfo(g_vis_sess->session, 0, &tinfo), "VisionGetInputTypeInfo");
        const OrtTensorTypeAndShapeInfo* sinfo = nullptr;
        ort.check(ort.api()->CastTypeInfoToTensorInfo(tinfo, &sinfo), "VisionCastTensorInfo");
        size_t ndims = 0;
        ort.check(ort.api()->GetDimensionsCount(sinfo, &ndims), "VisionDimsCount");
        std::vector<int64_t> dims(ndims, 0);
        ort.check(ort.api()->GetDimensions(sinfo, dims.data(), ndims), "VisionDims");
        ort.api()->ReleaseTypeInfo(tinfo);

        if (dims.size() == 4 && dims[1] == 3) {
            g_nchw = true;
            g_input_size = (dims[2] > 0) ? static_cast<int>(dims[2]) : 448;
        } else {
            g_nchw = false;
            g_input_size = (dims.size() == 4 && dims[1] > 0) ? static_cast<int>(dims[1]) : 448;
        }
        std::cout << "[Vision] Loaded WD-ViT-Tagger-v3 (" << g_input_size << "x" << g_input_size
                  << (g_nchw ? " NCHW" : " NHWC") << ", " << g_tag_index.size() << " tags)\n";
        return true;
    } catch (const std::exception& e) {
        std::cerr << "[Vision] Load error: " << e.what() << "\n";
        g_vis_sess.reset();
        return false;
    }
}

bool panel_vision_available() {
    return init_panel_vision();
}

void reset_panel_vision() {
    std::lock_guard<std::mutex> lk(g_vis_mu);
    g_vis_sess.reset();
    g_tag_index.clear();
    g_vis_attempted = false;
}

PanelVisualTraits analyze_panel_visuals(const ImageBGR& panel_bgr) {
    PanelVisualTraits out;
    if (panel_bgr.empty() || !init_panel_vision()) return out;

    const int h = panel_bgr.height;
    const int w = panel_bgr.width;
    const int side = std::max(h, w);

    // Pad onto white square canvas
    ImageBGR canvas;
    canvas.width = side;
    canvas.height = side;
    canvas.data.assign(static_cast<size_t>(side) * side * 3, 255);
    const int dy = (side - h) / 2;
    const int dx = (side - w) / 2;
    for (int y = 0; y < h; ++y) {
        std::copy_n(panel_bgr.row(y), static_cast<size_t>(w) * 3, canvas.row(dy + y) + static_cast<size_t>(dx) * 3);
    }

    const int sz = g_input_size;
    ImageBGR resized = (side > sz) ? resize_bgr_area(canvas, sz, sz) : resize_bgr_bilinear(canvas, sz, sz);

    const size_t pixels = static_cast<size_t>(sz) * sz;
    std::vector<float> input_buf(pixels * 3);
    std::vector<int64_t> shape;
    if (g_nchw) {
        shape = {1, 3, sz, sz};
        for (size_t i = 0; i < pixels; ++i) {
            input_buf[i] = static_cast<float>(resized.data[i * 3 + 0]);
            input_buf[pixels + i] = static_cast<float>(resized.data[i * 3 + 1]);
            input_buf[2 * pixels + i] = static_cast<float>(resized.data[i * 3 + 2]);
        }
    } else {
        shape = {1, sz, sz, 3};
        for (size_t i = 0; i < pixels * 3; ++i) {
            input_buf[i] = static_cast<float>(resized.data[i]);
        }
    }

    auto& ort = OrtRuntime::instance();
    OrtValue* in_tensor = nullptr;
    OrtValue* out_tensor = nullptr;
    try {
        in_tensor = ort.make_f32_tensor(input_buf.data(), input_buf.size(), shape);
        const char* in_names[] = {g_vis_sess->input_names[0].c_str()};
        const char* out_names[] = {g_vis_sess->output_names[0].c_str()};
        ort.check(ort.api()->Run(g_vis_sess->session, nullptr, in_names, &in_tensor, 1, out_names, 1, &out_tensor),
                  "VisionRun");

        auto out_shape = ort.tensor_shape(out_tensor);
        size_t total = 1;
        for (auto d : out_shape) total *= static_cast<size_t>(std::max<int64_t>(1, d));
        float* probs = nullptr;
        ort.check(ort.api()->GetTensorMutableData(out_tensor, reinterpret_cast<void**>(&probs)), "VisionOutData");

        auto p = [&](const char* tag) -> float {
            auto it = g_tag_index.find(tag);
            if (it == g_tag_index.end() || it->second >= total) return 0.0f;
            return probs[it->second];
        };
        auto max_of = [&](std::initializer_list<const char*> tags) -> float {
            float m = 0.0f;
            for (const char* t : tags) m = std::max(m, p(t));
            return m;
        };

        float male_core = max_of({"1boy", "2boys", "3boys", "multiple_boys", "male_focus", "solo_male"});
        float female_core = max_of({"1girl", "2girls", "3girls", "multiple_girls", "female_focus"});
        float male_hint = max_of({"facial_hair", "mustache", "beard", "stubble", "muscular_male", "adam's_apple"});
        float female_hint = max_of({"breasts", "cleavage", "lipstick", "skirt", "dress", "ribbon"});
        float male_score = std::min(1.0f, male_core + 0.25f * male_hint);
        float female_score = std::min(1.0f, female_core + 0.25f * female_hint);

        float solo_score = p("solo");
        float multi_score = max_of({"2boys", "2girls", "3boys", "3girls", "multiple_boys", "multiple_girls", "crowd"});

        std::string gender = "neutral";
        if (std::max(male_score, female_score) >= 0.22f) {
            gender = (male_score >= female_score * 0.85f) ? "male" : "female";
        }

        std::string age_group = "teen";
        if (max_of({"old", "old_man", "old_woman", "wrinkles", "grey_hair"}) >= 0.45f) {
            age_group = "elder";
        } else if (max_of({"child", "loli", "shota", "toddler"}) >= 0.50f) {
            age_group = "child";
        } else if (max_of({"mature_male", "mature_female", "facial_hair", "mustache", "beard"}) >= 0.40f) {
            age_group = "adult";
        }

        static const std::pair<const char*, const char*> kEmoTags[] = {
            {"screaming", "furious"}, {"shouting", "furious"}, {"angry", "furious"},
            {"crying", "sad"},        {"tears", "sad"},        {"blushing", "tender"},
            {"smug", "smug"},         {"evil_smile", "menacing"}, {"grin", "excited"},
            {"smile", "happy"},       {"surprised", "shocked"}, {"sweatdrop", "nervous"},
            {"serious", "serious"},
        };
        float best_emo_p = 0.42f;
        std::optional<std::string> visual_emotion;
        for (const auto& [tag, emo] : kEmoTags) {
            float v = p(tag);
            if (v > best_emo_p) {
                best_emo_p = v;
                visual_emotion = emo;
            }
        }

        float crowd_p = std::max({p("crowd"), p("audience"), std::min(p("6+boys"), p("multiple_girls"))});
        float rain_p = std::max({p("rain"), p("raining"), p("umbrella")});
        float explosion_p = std::max({p("explosion"), p("destruction"), p("debris")});
        float sword_p = std::max({p("sword"), p("holding_sword"), p("katana")});
        float battle_p = std::max({p("battle"), p("duel"), p("fighting"), p("weapon"), p("emphasis_lines"), explosion_p});
        float magic_p = std::max({p("lightning"), p("electricity"), p("magic"), p("energy"), p("beam"), p("aura")});
        float fire_p = std::max({p("fire"), p("flames"), p("burning")});
        float outdoor_p = std::max({p("outdoors"), p("sky"), p("cloud"), p("mountain"), p("tree"), p("rock"), p("wind")});
        float dark_p = std::max({p("dark"), p("night"), p("shadow"), p("horror"), p("monster")});
        float emotional_p = std::max({p("blood_on_face"), p("crying"), p("tears"), p("spoken_ellipsis")});

        std::string scene_ambience = "quiet_indoor";
        if (crowd_p >= 0.42f) scene_ambience = "crowd_arena";
        else if (rain_p >= 0.35f) scene_ambience = "rain_night";
        else if (emotional_p >= 0.55f && explosion_p < 0.30f && p("battle") < 0.40f) scene_ambience = "emotional_calm";
        else if (battle_p >= 0.38f || magic_p >= 0.35f || fire_p >= 0.40f) scene_ambience = "battle_tension";
        else if (dark_p >= 0.42f) scene_ambience = "ominous_dark";
        else if (outdoor_p >= 0.36f) scene_ambience = "wind_outdoor";

        std::optional<std::string> sfx_label, sfx_cue;
        if (explosion_p >= 0.38f) {
            sfx_label = "Explosion"; sfx_cue = "explosion";
        } else if (crowd_p >= 0.44f) {
            sfx_label = "Crowd roar"; sfx_cue = "crowd_cheer";
        } else if (sword_p >= 0.55f && (battle_p >= 0.32f || p("blood") >= 0.40f)) {
            sfx_label = "Blade clash"; sfx_cue = "sword_clash";
        } else if (magic_p >= 0.38f) {
            sfx_label = "Energy surge"; sfx_cue = "magic_energy";
        } else if (fire_p >= 0.42f) {
            sfx_label = "Fire rush"; sfx_cue = "wind_whoosh";
        } else if (p("sound_effects") >= 0.45f || p("emphasis_lines") >= 0.40f) {
            sfx_label = "Dramatic impact"; sfx_cue = "menacing_rumble";
        }

        out.gender = gender;
        out.age_group = age_group;
        out.male_score = std::round(male_score * 1000.0f) / 1000.0f;
        out.female_score = std::round(female_score * 1000.0f) / 1000.0f;
        out.solo_score = std::round(solo_score * 1000.0f) / 1000.0f;
        out.multi_score = std::round(multi_score * 1000.0f) / 1000.0f;
        out.visual_emotion = visual_emotion;
        out.scene_ambience = scene_ambience;
        out.scene_sfx_label = sfx_label;
        out.scene_sfx_cue = sfx_cue;
        out.available = true;
    } catch (const std::exception& e) {
        std::cerr << "[Vision] Inference error: " << e.what() << "\n";
    }

    if (in_tensor) ort.api()->ReleaseValue(in_tensor);
    if (out_tensor) ort.api()->ReleaseValue(out_tensor);
    return out;
}

}  // namespace koma
