#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "../third_party/json.hpp"

namespace koma {

using json = nlohmann::json;

struct Panel {
    int index = 0;
    std::vector<double> bbox;       // normalized [x1, y1, x2, y2]
    std::vector<int> bbox_px;       // pixel [x1, y1, x2, y2]
    std::vector<int> crop_box_px;   // padded pixel crop
    std::vector<double> crop_bbox;  // padded normalized crop
    std::string side = "single";    // single | right | left | center
    double confidence = 1.0;
    std::string crop_url;
};

struct SfxEvent {
    std::string label;
    std::string cue;
    std::string source = "written";  // japanese | written | scene
};

struct ScriptLine {
    std::string speaker;
    std::string speaker_archetype;
    std::string type = "dialogue";  // dialogue | thought | narration | sfx
    std::string text;
    std::string emotion = "determined";
    double intensity = 0.55;
    std::string delivery;
    std::optional<std::string> sfx_cue;
};

struct PanelScript {
    int panel_index = 0;
    std::string panel_mood = "quiet";
    std::string panel_ambience = "quiet_indoor";
    std::vector<SfxEvent> sfx_events;
    std::vector<ScriptLine> lines;
};

struct BrowserVoice {
    std::string gender = "neutral";
    double pitch = 1.0;
    double rate = 1.0;
};

struct CastMember {
    std::string name;
    std::string archetype;
    std::string gender = "neutral";
    std::string age_group = "adult";
    std::string voice_id = "Puck";
    bool voice_locked = false;
    BrowserVoice browser_voice;
    int first_seen_panel = 0;
    int line_count = 0;
};

struct Cast {
    std::string series_id;
    std::map<std::string, CastMember> members;
};

struct PageDoc {
    std::string page_id;
    std::string series_id;
    std::string filename;
    int width = 0;
    int height = 0;
    std::string reading_direction = "rtl";
    bool is_spread = false;
    std::string detector = "cpp_native";
    std::string image_url;
    std::vector<Panel> panels;
    std::vector<PanelScript> scripts;
    std::string script_status = "none";
    std::string vlm_mode;
    std::string created_at;
};

struct BookDoc {
    std::string book_id;
    std::string series_id;
    std::string title;
    std::string filename;
    std::string kind = "cbz";  // cbz | pdf | web
    int page_count = 0;
    std::string reading_direction = "rtl";
    std::vector<std::string> entries;
    std::vector<std::string> web_image_urls;
    std::string source_url;
    std::map<int, std::string> page_ids;
    std::string collection_id;
    std::string chapter_id;
    std::string created_at;
};

struct ChapterItem {
    std::string chapter_id;
    std::string book_id;
    std::string title;
    std::string filename;
    std::string kind = "cbz";  // cbz | pdf | web
    int page_count = 0;
    int last_page_index = 0;
    int last_panel_index = 0;
    int last_line_index = 0;
    std::string status = "unread";  // unread | reading | completed
    bool phase_cleaned = false;
    std::string updated_at;
    std::string completed_at;
};

struct CollectionDoc {
    std::string collection_id;
    std::string name;
    std::string series_id;
    std::string reading_direction = "rtl";
    std::string created_at;
    std::string updated_at;
    std::vector<ChapterItem> chapters;
};

// ---------------- JSON serialization ----------------
inline void to_json(json& j, const Panel& p) {
    j = json{{"index", p.index}, {"bbox", p.bbox}, {"bbox_px", p.bbox_px}, {"crop_box_px", p.crop_box_px},
             {"crop_bbox", p.crop_bbox}, {"side", p.side}, {"confidence", p.confidence}, {"crop_url", p.crop_url}};
}
inline void from_json(const json& j, Panel& p) {
    p.index = j.value("index", 0);
    p.bbox = j.value("bbox", std::vector<double>{});
    p.bbox_px = j.value("bbox_px", std::vector<int>{});
    p.crop_box_px = j.value("crop_box_px", std::vector<int>{});
    p.crop_bbox = j.value("crop_bbox", std::vector<double>{});
    p.side = j.value("side", std::string("single"));
    p.confidence = j.value("confidence", 1.0);
    p.crop_url = j.value("crop_url", std::string{});
}

inline void to_json(json& j, const SfxEvent& e) {
    j = json{{"label", e.label}, {"cue", e.cue}, {"source", e.source}};
}
inline void from_json(const json& j, SfxEvent& e) {
    e.label = j.value("label", std::string{});
    e.cue = j.value("cue", std::string{});
    e.source = j.value("source", std::string("written"));
}

inline void to_json(json& j, const ScriptLine& l) {
    j = json{{"speaker", l.speaker}, {"speaker_archetype", l.speaker_archetype}, {"type", l.type},
             {"text", l.text}, {"emotion", l.emotion}, {"intensity", l.intensity}, {"delivery", l.delivery},
             {"sfx_cue", l.sfx_cue.has_value() ? json(*l.sfx_cue) : json(nullptr)}};
}
inline void from_json(const json& j, ScriptLine& l) {
    l.speaker = j.value("speaker", std::string{});
    l.speaker_archetype = j.value("speaker_archetype", std::string{});
    l.type = j.value("type", std::string("dialogue"));
    l.text = j.value("text", std::string{});
    l.emotion = j.value("emotion", std::string("determined"));
    l.intensity = j.value("intensity", 0.55);
    l.delivery = j.value("delivery", std::string{});
    if (j.contains("sfx_cue") && j["sfx_cue"].is_string()) l.sfx_cue = j["sfx_cue"].get<std::string>();
    else l.sfx_cue.reset();
}

inline void to_json(json& j, const PanelScript& ps) {
    j = json{{"panel_index", ps.panel_index}, {"panel_mood", ps.panel_mood},
             {"panel_ambience", ps.panel_ambience}, {"sfx_events", ps.sfx_events}, {"lines", ps.lines}};
}
inline void from_json(const json& j, PanelScript& ps) {
    ps.panel_index = j.value("panel_index", 0);
    ps.panel_mood = j.value("panel_mood", std::string("quiet"));
    ps.panel_ambience = j.value("panel_ambience", std::string("quiet_indoor"));
    ps.sfx_events = j.value("sfx_events", std::vector<SfxEvent>{});
    ps.lines = j.value("lines", std::vector<ScriptLine>{});
}

inline void to_json(json& j, const BrowserVoice& bv) {
    j = json{{"gender", bv.gender}, {"pitch", bv.pitch}, {"rate", bv.rate}};
}
inline void from_json(const json& j, BrowserVoice& bv) {
    bv.gender = j.value("gender", std::string("neutral"));
    bv.pitch = j.value("pitch", 1.0);
    bv.rate = j.value("rate", 1.0);
}

inline void to_json(json& j, const CastMember& m) {
    j = json{{"name", m.name}, {"archetype", m.archetype}, {"gender", m.gender}, {"age_group", m.age_group},
             {"voice_id", m.voice_id}, {"voice_locked", m.voice_locked}, {"browser_voice", m.browser_voice},
             {"first_seen_panel", m.first_seen_panel}, {"line_count", m.line_count}};
}
inline void from_json(const json& j, CastMember& m) {
    m.name = j.value("name", std::string{});
    m.archetype = j.value("archetype", std::string{});
    m.gender = j.value("gender", std::string("neutral"));
    m.age_group = j.value("age_group", std::string("adult"));
    m.voice_id = j.value("voice_id", std::string("Puck"));
    m.voice_locked = j.value("voice_locked", false);
    if (j.contains("browser_voice")) m.browser_voice = j["browser_voice"].get<BrowserVoice>();
    m.first_seen_panel = j.value("first_seen_panel", 0);
    m.line_count = j.value("line_count", 0);
}

inline void to_json(json& j, const Cast& c) {
    j = json{{"series_id", c.series_id}, {"members", c.members}};
}
inline void from_json(const json& j, Cast& c) {
    c.series_id = j.value("series_id", std::string("default"));
    c.members = j.value("members", std::map<std::string, CastMember>{});
}

inline void to_json(json& j, const PageDoc& d) {
    j = json{{"page_id", d.page_id}, {"series_id", d.series_id}, {"filename", d.filename}, {"width", d.width},
             {"height", d.height}, {"reading_direction", d.reading_direction}, {"is_spread", d.is_spread},
             {"detector", d.detector}, {"image_url", d.image_url}, {"panels", d.panels}, {"scripts", d.scripts},
             {"script_status", d.script_status}, {"vlm_mode", d.vlm_mode}, {"created_at", d.created_at}};
}
inline void from_json(const json& j, PageDoc& d) {
    d.page_id = j.value("page_id", std::string{});
    d.series_id = j.value("series_id", std::string("default"));
    d.filename = j.value("filename", std::string("page"));
    d.width = j.value("width", 0);
    d.height = j.value("height", 0);
    d.reading_direction = j.value("reading_direction", std::string("rtl"));
    d.is_spread = j.value("is_spread", false);
    d.detector = j.value("detector", std::string("cpp_native"));
    d.image_url = j.value("image_url", std::string{});
    d.panels = j.value("panels", std::vector<Panel>{});
    d.scripts = j.value("scripts", std::vector<PanelScript>{});
    d.script_status = j.value("script_status", std::string("none"));
    d.vlm_mode = j.value("vlm_mode", std::string{});
    d.created_at = j.value("created_at", std::string{});
}

inline void to_json(json& j, const BookDoc& b) {
    json pids = json::object();
    for (const auto& [k, v] : b.page_ids) pids[std::to_string(k)] = v;
    j = json{{"book_id", b.book_id}, {"series_id", b.series_id}, {"title", b.title}, {"filename", b.filename},
             {"kind", b.kind}, {"page_count", b.page_count}, {"reading_direction", b.reading_direction},
             {"entries", b.entries}, {"web_image_urls", b.web_image_urls}, {"source_url", b.source_url},
             {"page_ids", pids}, {"collection_id", b.collection_id}, {"chapter_id", b.chapter_id},
             {"created_at", b.created_at}};
}
inline void from_json(const json& j, BookDoc& b) {
    b.book_id = j.value("book_id", std::string{});
    b.series_id = j.value("series_id", std::string("default"));
    b.title = j.value("title", std::string{});
    b.filename = j.value("filename", std::string{});
    b.kind = j.value("kind", std::string("cbz"));
    b.page_count = j.value("page_count", 0);
    b.reading_direction = j.value("reading_direction", std::string("rtl"));
    b.entries = j.value("entries", std::vector<std::string>{});
    b.web_image_urls = j.value("web_image_urls", std::vector<std::string>{});
    b.source_url = j.value("source_url", std::string{});
    b.collection_id = j.value("collection_id", std::string{});
    b.chapter_id = j.value("chapter_id", std::string{});
    b.page_ids.clear();
    if (j.contains("page_ids") && j["page_ids"].is_object()) {
        for (auto it = j["page_ids"].begin(); it != j["page_ids"].end(); ++it) {
            b.page_ids[std::stoi(it.key())] = it.value().get<std::string>();
        }
    }
    b.created_at = j.value("created_at", std::string{});
}

inline void to_json(json& j, const ChapterItem& c) {
    j = json{{"chapter_id", c.chapter_id}, {"book_id", c.book_id}, {"title", c.title}, {"filename", c.filename},
             {"kind", c.kind}, {"page_count", c.page_count}, {"last_page_index", c.last_page_index},
             {"last_panel_index", c.last_panel_index}, {"last_line_index", c.last_line_index},
             {"status", c.status}, {"phase_cleaned", c.phase_cleaned}, {"updated_at", c.updated_at},
             {"completed_at", c.completed_at}};
}
inline void from_json(const json& j, ChapterItem& c) {
    c.chapter_id = j.value("chapter_id", std::string{});
    c.book_id = j.value("book_id", std::string{});
    c.title = j.value("title", std::string{});
    c.filename = j.value("filename", std::string{});
    c.kind = j.value("kind", std::string("cbz"));
    c.page_count = j.value("page_count", 0);
    c.last_page_index = j.value("last_page_index", 0);
    c.last_panel_index = j.value("last_panel_index", 0);
    c.last_line_index = j.value("last_line_index", 0);
    c.status = j.value("status", std::string("unread"));
    c.phase_cleaned = j.value("phase_cleaned", false);
    c.updated_at = j.value("updated_at", std::string{});
    c.completed_at = j.value("completed_at", std::string{});
}

inline void to_json(json& j, const CollectionDoc& c) {
    j = json{{"collection_id", c.collection_id}, {"name", c.name}, {"series_id", c.series_id},
             {"reading_direction", c.reading_direction}, {"created_at", c.created_at},
             {"updated_at", c.updated_at}, {"chapters", c.chapters}};
}
inline void from_json(const json& j, CollectionDoc& c) {
    c.collection_id = j.value("collection_id", std::string{});
    c.name = j.value("name", std::string{});
    c.series_id = j.value("series_id", std::string("default"));
    c.reading_direction = j.value("reading_direction", std::string("rtl"));
    c.created_at = j.value("created_at", std::string{});
    c.updated_at = j.value("updated_at", std::string{});
    c.chapters = j.value("chapters", std::vector<ChapterItem>{});
}

}  // namespace koma
