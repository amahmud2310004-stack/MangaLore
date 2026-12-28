#include "local_ocr.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <future>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <numeric>
#include <queue>
#include <set>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include "ort_runtime.hpp"
#include "panel_detector.hpp"
#include "panel_vision.hpp"
#include "paths.hpp"
#include "sysinfo.hpp"

namespace koma {

namespace {

constexpr float kPi = 3.14159265358979323846f;

std::mutex g_ocr_mu;
bool g_ocr_attempted = false;
std::mutex g_ch_mu;
bool g_ch_attempted = false;
std::unique_ptr<OrtSessionHandle> g_det_sess;
std::unique_ptr<OrtSessionHandle> g_en_rec_sess;
std::unique_ptr<OrtSessionHandle> g_ch_rec_sess;

std::vector<std::string> g_en_dict;  // index 0="blank", 1..N=chars, N+1=" "
std::vector<std::string> g_ch_dict;
std::unordered_map<std::string, float> g_word_cost;
int g_max_word_len = 20;

// -------------------- UTF-8 & string helpers --------------------
std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        if (static_cast<unsigned char>(c) < 128) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string to_upper_ascii(std::string s) {
    for (char& c : s) {
        if (static_cast<unsigned char>(c) < 128) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return s;
}

std::string trim_str(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::vector<std::string> split_ws(const std::string& s) {
    std::vector<std::string> out;
    std::istringstream iss(s);
    std::string tok;
    while (iss >> tok) out.push_back(tok);
    return out;
}

std::string join_ws(const std::vector<std::string>& v, const std::string& sep = " ") {
    std::string out;
    for (size_t i = 0; i < v.size(); ++i) {
        if (i) out += sep;
        out += v[i];
    }
    return out;
}

bool decode_utf8_next(const std::string& s, size_t& i, uint32_t& cp) {
    if (i >= s.size()) return false;
    unsigned char c0 = static_cast<unsigned char>(s[i]);
    if (c0 < 0x80) {
        cp = c0;
        ++i;
        return true;
    } else if ((c0 & 0xE0) == 0xC0 && i + 1 < s.size()) {
        cp = ((c0 & 0x1F) << 6) | (static_cast<unsigned char>(s[i + 1]) & 0x3F);
        i += 2;
        return true;
    } else if ((c0 & 0xF0) == 0xE0 && i + 2 < s.size()) {
        cp = ((c0 & 0x0F) << 12) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 6) |
             (static_cast<unsigned char>(s[i + 2]) & 0x3F);
        i += 3;
        return true;
    } else if ((c0 & 0xF8) == 0xF0 && i + 3 < s.size()) {
        cp = ((c0 & 0x07) << 18) | ((static_cast<unsigned char>(s[i + 1]) & 0x3F) << 12) |
             ((static_cast<unsigned char>(s[i + 2]) & 0x3F) << 6) | (static_cast<unsigned char>(s[i + 3]) & 0x3F);
        i += 4;
        return true;
    }
    cp = c0;
    ++i;
    return true;
}

bool has_japanese_kana(const std::string& s) {
    size_t i = 0;
    uint32_t cp = 0;
    while (decode_utf8_next(s, i, cp)) {
        if (cp >= 0x3040 && cp <= 0x30FF) return true;
    }
    return false;
}

bool has_two_katakana(const std::string& s) {
    int run = 0;
    size_t i = 0;
    uint32_t cp = 0;
    while (decode_utf8_next(s, i, cp)) {
        if (cp >= 0x30A0 && cp <= 0x30FF) {
            if (++run >= 2) return true;
        } else {
            run = 0;
        }
    }
    return false;
}

bool has_non_latin_cjk(const std::string& s) {
    size_t i = 0;
    uint32_t cp = 0;
    while (decode_utf8_next(s, i, cp)) {
        if (cp > 0x024F && cp != 0x2026 && cp != 0x2014 && cp != 0x2013 && cp != 0x2019 && cp != 0x2018 &&
            cp != 0x201C && cp != 0x201D && cp != 0xFF01 && cp != 0xFF1F) {
            return true;
        }
    }
    return false;
}

void replace_all(std::string& s, const std::string& from, const std::string& to) {
    if (from.empty()) return;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
}

bool load_ctc_dict(const fs::path& p, std::vector<std::string>& dict) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    dict.clear();
    dict.emplace_back("");  // index 0 = CTC blank
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        dict.push_back(line);
    }
    dict.emplace_back(" ");  // last index = space
    return dict.size() > 2;
}

void load_word_dict(const fs::path& p) {
    std::ifstream in(p);
    if (!in) return;
    g_word_cost.clear();
    // Same Zipf cost scale as wordninja (~125k corpus log normalization)
    const double log_n = std::log(125000.0);
    std::string w;
    size_t rank = 0;
    while (std::getline(in, w)) {
        if (!w.empty() && w.back() == '\r') w.pop_back();
        if (w.empty()) continue;
        float cost = static_cast<float>(std::log((static_cast<double>(rank) + 1.0) * log_n));
        g_word_cost.emplace(w, cost);
        g_max_word_len = std::max(g_max_word_len, static_cast<int>(w.size()));
        ++rank;
    }
}

// -------------------- Lexicons & SFX tables --------------------
const std::unordered_set<std::string>& valid_2_words() {
    static const std::unordered_set<std::string> s = {
        "am", "an", "as", "at", "be", "by", "do", "go", "he", "hi", "if", "in",
        "is", "it", "me", "my", "no", "of", "oh", "ok", "on", "or", "so", "to",
        "up", "us", "we", "ah", "ha", "hm", "uh", "um", "yo", "ki"
    };
    return s;
}

const std::unordered_set<std::string>& real_short_dialogue() {
    static const std::unordered_set<std::string> s = {
        "no", "yes", "ok", "okay", "hey", "wait", "stop", "run", "what", "why", "who",
        "how", "now", "here", "heh", "huh", "hmph", "tch", "tsk", "wow", "die", "help",
        "look", "go", "come", "move", "damn", "crap", "ouch", "ow", "ugh", "whoa", "nice",
        "good", "fine", "sure", "well", "sorry", "thanks", "please", "enough", "impossible",
        "incredible", "bastard", "idiot", "fool", "monster", "brother", "sister", "sensei",
        "captain", "master", "mother", "father", "mom", "dad", "demon", "destroyer"
    };
    return s;
}

const std::unordered_set<std::string>& sfx_words() {
    static const std::unordered_set<std::string> s = {
        "kree", "ikree", "kre", "blam", "bablamm", "ba-blam", "shree", "shreeee", "dak",
        "clonk", "thud", "whud", "boom", "kaboom", "ka-boom", "kabooooom", "ka-booooom",
        "whoosh", "swoosh", "hwoooo", "hwooo", "krak", "zzt", "scree", "bam", "pow", "wham",
        "slam", "crash", "crack", "snap", "slash", "swish", "zing", "fwoosh", "rumble",
        "creak", "creeak", "creeeak", "gii", "ba-dump", "doki", "dokun", "drip", "splash",
        "shatter", "clang", "clink", "clank", "ring", "ding", "buzz", "hiss", "roar", "growl",
        "snarl", "grr", "fsh", "vwoom", "grunch", "krikk", "zwah", "hree", "clasha", "clashm",
        "ghk", "hff", "yeep", "bang", "dah", "aah", "aaah", "aaa", "yaaa", "yaaaah", "yaaaaaah",
        "raaaah", "dogoon", "dozuun", "gogogo", "shakin", "zuba", "kiin", "biribiri", "bachi"
    };
    return s;
}

std::optional<std::string> ja_sfx_cue(const std::string& text) {
    if (!has_japanese_kana(text)) return std::nullopt;
    static const std::vector<std::pair<std::vector<const char*>, const char*>> kJaMap = {
        {{"ドゴ", "ドズ", "ドン", "ドォ", "ボゴ", "バァン", "バーン", "ドッカ", "ボーン", "ズド"}, "explosion"},
        {{"ガッ", "ガン", "バキ", "ドカ", "ゴッ", "ボカ", "ダン", "バン", "メキ", "グシャ", "ベキ"}, "heavy_impact"},
        {{"ギィ", "キィ", "シャキ", "ズバ", "ザン", "ガキ", "キン", "ギン", "シュパ", "カキン", "ジャキ"}, "sword_clash"},
        {{"ビリ", "バチ", "ピカ", "ジジ", "バチッ", "ゴロゴロ", "パチ"}, "magic_energy"},
        {{"シュッ", "ビュ", "ヒュ", "ゴォ", "ブォ", "サッ", "フッ", "ザァ", "ブワ"}, "wind_whoosh"},
        {{"ワァ", "オオ", "キャー", "ザワ", "ワー", "ウォォ"}, "crowd_cheer"},
        {{"ゴゴ", "ズン", "ズズ", "ドド", "ググ"}, "menacing_rumble"},
        {{"ドキ", "ドクン", "トクン", "ドキン"}, "heartbeat"},
        {{"ザッ", "ダッ", "タタタ", "コツコツ", "ドタ", "スタ"}, "heavy_footsteps"},
        {{"ギー", "キィー", "ガチャ", "ギギ"}, "door_creak"},
        {{"パリン", "ガシャン", "バリン", "ピキ", "パリ"}, "shatter"},
        {{"ザー", "シトシト", "ポツポツ", "パラパラ"}, "rain"},
        {{"チーン", "リン", "カーン", "キンコン"}, "bell"},
        {{"ハッ", "ヒッ", "ハァ", "ゼェ"}, "gasp"},
    };
    for (const auto& [pats, cue] : kJaMap) {
        for (const char* p : pats) {
            if (text.find(p) != std::string::npos) return std::string(cue);
        }
    }
    if (has_two_katakana(text)) return std::string("heavy_impact");
    return std::nullopt;
}

std::optional<std::string> sfx_cue_for(const std::string& text) {
    if (auto ja = ja_sfx_cue(text)) return ja;
    std::string low = to_lower_ascii(text);
    static const std::vector<std::pair<std::vector<const char*>, const char*>> kEnMap = {
        {{"kree", "kre", "shree", "scree", "clash", "clang", "slash", "shakin", "zuba", "kiin", "sword"}, "sword_clash"},
        {{"kaboom", "ka-boo", "kaboo", "blam", "boom", "dogoon", "dozuun", "explo"}, "explosion"},
        {{"whud", "thud", "slam", "crash", "bam", "wham", "pow", "clonk", "dak", "grunch", "bang", "doka", "baki"}, "heavy_impact"},
        {{"zzt", "krak", "vwoom", "zing", "buzz", "biribiri", "bachi", "spark", "zap"}, "magic_energy"},
        {{"hwoo", "whoosh", "swoosh", "fwoosh", "swish", "zwah", "hree", "fsh", "wind"}, "wind_whoosh"},
        {{"yaaa", "waaa", "cheer", "roar"}, "crowd_cheer"},
        {{"gogogo", "rumble", "zun", "dodo"}, "menacing_rumble"},
        {{"krikk", "crack", "shatter", "snap"}, "shatter"},
        {{"creak", "creeak", "creeeak", "gii"}, "door_creak"},
        {{"step", "stomp", "foot"}, "heavy_footsteps"},
        {{"dump", "doki", "dokun", "heart", "thump"}, "heartbeat"},
        {{"ring", "ding", "clink", "clank", "bell", "chime"}, "bell"},
        {{"gasp", "sigh", "pant", "ghk", "hff", "yeep"}, "gasp"},
    };
    for (const auto& [pats, cue] : kEnMap) {
        for (const char* p : pats) {
            if (low.find(p) != std::string::npos) return std::string(cue);
        }
    }
    return std::nullopt;
}

bool is_credit_text(const std::string& txt) {
    std::string low = to_lower_ascii(trim_str(txt));
    if (low.find("translation") != std::string::npos && low.find(':') != std::string::npos) return true;
    if (low.find("lettering") != std::string::npos && low.find(':') != std::string::npos) return true;
    if (low.find("typesetting") != std::string::npos && low.find(':') != std::string::npos) return true;
    if (low.find("viz media") != std::string::npos || low.find("vizmedia") != std::string::npos) return true;
    if (low.find("shonen jump") != std::string::npos || low.find("shonenjump") != std::string::npos) return true;
    if (low.find("story & art by") != std::string::npos || low.find("story and art by") != std::string::npos) return true;
    // "BY YUKI TABATA" (3 tokens starting with "by ")
    auto toks = split_ws(low);
    if (toks.size() == 3 && toks[0] == "by") {
        bool alpha1 = !toks[1].empty() && std::all_of(toks[1].begin(), toks[1].end(), [](unsigned char c) { return std::isalpha(c) || c >= 128; });
        bool alpha2 = !toks[2].empty() && std::all_of(toks[2].begin(), toks[2].end(), [](unsigned char c) { return std::isalpha(c) || c >= 128; });
        if (alpha1 && alpha2) return true;
    }
    return false;
}

bool is_narration_text(const std::string& txt) {
    std::string low = to_lower_ascii(trim_str(txt));
    // Strip leading comic bullet / asterisk symbols like "* Page 391: ..."
    size_t k = 0;
    while (k < low.size() && !std::isalnum(static_cast<unsigned char>(low[k]))) ++k;
    low = low.substr(k);
    auto starts_num = [&](const char* prefix) {
        size_t plen = std::strlen(prefix);
        if (low.compare(0, plen, prefix) != 0) return false;
        size_t p = plen;
        while (p < low.size() && std::isspace(static_cast<unsigned char>(low[p]))) ++p;
        return p < low.size() && std::isdigit(static_cast<unsigned char>(low[p]));
    };
    if (starts_num("page") || starts_num("chapter")) return true;
    if (low.rfind("to be continued", 0) == 0) return true;
    return false;
}

// -------------------- Wordninja DP fused-word splitter --------------------
std::vector<std::string> wordninja_split(const std::string& s) {
    const int n = static_cast<int>(s.size());
    if (n == 0 || g_word_cost.empty()) return {s};
    std::vector<float> cost(n + 1, 1e9f);
    std::vector<int> best_len(n + 1, 1);
    cost[0] = 0.0f;

    for (int i = 1; i <= n; ++i) {
        int lim = std::min(i, g_max_word_len);
        for (int k = 1; k <= lim; ++k) {
            std::string sub = s.substr(i - k, k);
            auto it = g_word_cost.find(sub);
            float c = (it != g_word_cost.end()) ? it->second : 1e6f;
            if (cost[i - k] + c < cost[i]) {
                cost[i] = cost[i - k] + c;
                best_len[i] = k;
            }
        }
    }
    std::vector<std::string> parts;
    int i = n;
    while (i > 0) {
        int k = best_len[i];
        parts.push_back(s.substr(i - k, k));
        i -= k;
    }
    std::reverse(parts.begin(), parts.end());
    return parts;
}

std::string split_fused_token(const std::string& token) {
    size_t i = 0, n = token.size();
    while (i < n && !std::isalpha(static_cast<unsigned char>(token[i]))) ++i;
    size_t j = i;
    while (j < n && std::isalpha(static_cast<unsigned char>(token[j]))) ++j;
    if (j <= i) return token;
    for (size_t k = j; k < n; ++k) {
        if (std::isalpha(static_cast<unsigned char>(token[k]))) return token;  // internal punctuation like hyphen/apostrophe
    }
    std::string lead = token.substr(0, i);
    std::string core = token.substr(i, j - i);
    std::string trail = token.substr(j);
    if (core.size() < 3) return token;

    std::string low = to_lower_ascii(core);
    auto orig_it = g_word_cost.find(low);
    bool has_orig = (orig_it != g_word_cost.end());
    float orig_cost = has_orig ? orig_it->second : 99.0f;
    if (has_orig && orig_cost <= 11.8f) return token;

    auto parts = wordninja_split(low);
    if (parts.size() < 2 || parts.size() > 3) return token;
    float total_cost = 0.0f;
    for (const auto& p : parts) {
        if (p.size() == 1 && p != "a" && p != "i") return token;
        if (p.size() == 2 && !valid_2_words().count(p)) return token;
        auto pit = g_word_cost.find(p);
        float c = (pit != g_word_cost.end()) ? pit->second : 99.0f;
        float limit = has_orig ? 11.5f : 12.6f;
        if (c > limit) return token;
        total_cost += c;
    }
    if (has_orig && total_cost > orig_cost - 1.5f) return token;

    bool all_upper = std::all_of(core.begin(), core.end(), [](unsigned char c) { return std::isupper(c); });
    std::string joined;
    for (size_t idx = 0; idx < parts.size(); ++idx) {
        if (idx) joined.push_back(' ');
        joined += all_upper ? to_upper_ascii(parts[idx]) : parts[idx];
    }
    return lead + joined + trail;
}

float english_quality(const std::string& text) {
    int total = 0, known = 0;
    std::string cur;
    auto flush = [&]() {
        if (cur.empty()) return;
        ++total;
        std::string low = to_lower_ascii(cur);
        size_t ap = low.find('\'');
        std::string base = (ap == std::string::npos) ? low : low.substr(0, ap);
        if (g_word_cost.count(base) || real_short_dialogue().count(base) || split_fused_token(cur) != cur) {
            ++known;
        }
        cur.clear();
    };
    for (unsigned char c : text) {
        if (std::isalpha(c) || c == '\'') cur.push_back(static_cast<char>(c));
        else flush();
    }
    flush();
    return total > 0 ? static_cast<float>(known) / static_cast<float>(total) : 0.0f;
}

std::string clean_line_text(const std::string& raw) {
    std::string txt = trim_str(raw);
    if (txt.empty()) return "";
    if (has_japanese_kana(txt)) return txt;

    replace_all(txt, "！", "!");
    replace_all(txt, "？", "?");
    replace_all(txt, "…", "...");
    replace_all(txt, "’", "'");
    replace_all(txt, "‘", "'");

    // Collapse 2+ dots to "..."
    std::string collapsed;
    for (size_t i = 0; i < txt.size();) {
        if (txt[i] == '.' && i + 1 < txt.size() && txt[i + 1] == '.') {
            while (i < txt.size() && txt[i] == '.') ++i;
            collapsed += "...";
        } else {
            collapsed.push_back(txt[i++]);
        }
    }

    auto toks = split_ws(collapsed);
    for (auto& t : toks) {
        // Common comic-font OCR fixes: 1T -> IT, 0F -> OF, 1'M/1'LL/1'VE/1'D -> I'..., IIWORD -> IWORD
        if (t == "0F") t = "OF";
        if (t.rfind("1T", 0) == 0 && (t.size() == 2 || !std::isalnum(static_cast<unsigned char>(t[2])))) {
            t[0] = 'I';
        }
        if (t.size() >= 3 && t[0] == '1' && t[1] == '\'') {
            std::string suf = to_upper_ascii(t.substr(2));
            if (suf == "M" || suf == "D" || suf == "LL" || suf == "VE") t[0] = 'I';
        }
        if (t.size() >= 4 && t[0] == 'I' && t[1] == 'I' && std::isupper(static_cast<unsigned char>(t[2])) &&
            std::isupper(static_cast<unsigned char>(t[3]))) {
            t.erase(0, 1);
        }
        t = split_fused_token(t);
    }
    return join_ws(toks);
}

bool is_mostly_upper(const std::string& text) {
    int letters = 0, upper = 0;
    for (unsigned char c : text) {
        if (std::isalpha(c)) {
            ++letters;
            if (std::isupper(c)) ++upper;
        }
    }
    return letters > 0 && (static_cast<float>(upper) / static_cast<float>(letters) >= 0.78f);
}

std::string to_natural_case(const std::string& text) {
    if (!is_mostly_upper(text)) return text;
    static const std::unordered_set<std::string> kKeepUpper = {
        "ok", "tv", "hp", "mp", "ko", "vs", "ai", "dna", "usa", "uk"
    };

    auto words = split_ws(text);
    std::vector<std::string> out;
    out.reserve(words.size());
    bool sent_start = true;

    for (const auto& w : words) {
        size_t i = 0, n = w.size();
        while (i < n && !std::isalpha(static_cast<unsigned char>(w[i]))) ++i;
        size_t j = n;
        while (j > i && !std::isalpha(static_cast<unsigned char>(w[j - 1]))) --j;
        if (i >= j) {
            out.push_back(w);
            if (!w.empty() && (w.back() == '.' || w.back() == '!' || w.back() == '?')) sent_start = true;
            continue;
        }
        std::string pre = w.substr(0, i);
        std::string core = w.substr(i, j - i);
        std::string post = w.substr(j);
        std::string low = to_lower_ascii(core);
        size_t ap = low.find('\'');
        std::string base = (ap == std::string::npos) ? low : low.substr(0, ap);

        std::string rep;
        if (base == "i") {
            rep = "I" + low.substr(1);
        } else if (kKeepUpper.count(base)) {
            rep = to_upper_ascii(low);
        } else if (core.find('-') != std::string::npos) {
            size_t start = 0;
            while (start <= low.size()) {
                size_t dash = low.find('-', start);
                std::string part = (dash == std::string::npos) ? low.substr(start) : low.substr(start, dash - start);
                if (!part.empty() && part.size() > 2 && !g_word_cost.count(part)) {
                    part[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(part[0])));
                }
                if (!rep.empty()) rep.push_back('-');
                rep += part;
                if (dash == std::string::npos) break;
                start = dash + 1;
            }
            if (sent_start && !rep.empty()) rep[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(rep[0])));
        } else {
            bool is_proper = (base.size() >= 3 && !g_word_cost.count(base));
            rep = low;
            if ((sent_start || is_proper) && !rep.empty()) {
                rep[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(rep[0])));
            }
        }
        out.push_back(pre + rep + post);
        bool ends_punct = !post.empty() && (post.back() == '.' || post.back() == '!' || post.back() == '?');
        bool ends_ellipsis = post.size() >= 3 && post.substr(post.size() - 3) == "...";
        sent_start = ends_punct && !ends_ellipsis;
    }
    return join_ws(out);
}

// -------------------- DBNet geometry (Convex Hull + MinAreaRect + Unclip) --------------------
struct Pt2f {
    float x = 0.0f;
    float y = 0.0f;
};

struct DetQuad {
    Pt2f pts[4];  // tl, tr, br, bl in original image coords
    float angle_deg = 0.0f;
};

static float cross2(const Pt2f& o, const Pt2f& a, const Pt2f& b) {
    return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
}

static std::vector<Pt2f> convex_hull(std::vector<Pt2f> pts) {
    if (pts.size() <= 2) return pts;
    std::sort(pts.begin(), pts.end(), [](const Pt2f& a, const Pt2f& b) {
        return a.x < b.x || (a.x == b.x && a.y < b.y);
    });
    std::vector<Pt2f> h;
    h.reserve(pts.size() * 2);
    for (const auto& p : pts) {
        while (h.size() >= 2 && cross2(h[h.size() - 2], h.back(), p) <= 0.0f) h.pop_back();
        h.push_back(p);
    }
    size_t lower = h.size() + 1;
    for (int i = static_cast<int>(pts.size()) - 2; i >= 0; --i) {
        while (h.size() >= lower && cross2(h[h.size() - 2], h.back(), pts[i]) <= 0.0f) h.pop_back();
        h.push_back(pts[i]);
    }
    if (!h.empty()) h.pop_back();
    return h;
}

static std::vector<DetQuad> db_postprocess(const float* pred, int det_w, int det_h, int orig_w, int orig_h,
                                           float thresh = 0.30f, float box_thresh = 0.43f, float unclip_ratio = 1.72f) {
    const int total = det_w * det_h;
    std::vector<uint8_t> bin(total, 0);
    for (int i = 0; i < total; ++i) {
        if (pred[i] > thresh) bin[i] = 1;
    }
    // 2x2 dilation matching RapidOCR DBPostProcess(use_dilation=True)
    std::vector<uint8_t> mask(total, 0);
    for (int y = 0; y < det_h; ++y) {
        for (int x = 0; x < det_w; ++x) {
            uint8_t v = bin[y * det_w + x];
            if (!v && x + 1 < det_w) v = bin[y * det_w + x + 1];
            if (!v && y + 1 < det_h) v = bin[(y + 1) * det_w + x];
            if (!v && x + 1 < det_w && y + 1 < det_h) v = bin[(y + 1) * det_w + x + 1];
            mask[y * det_w + x] = v;
        }
    }

    std::vector<uint8_t> visited(total, 0);
    std::vector<int> q;
    q.reserve(1024);
    std::vector<DetQuad> quads;

    const float sx = static_cast<float>(orig_w) / static_cast<float>(det_w);
    const float sy = static_cast<float>(orig_h) / static_cast<float>(det_h);

    int candidates = 0;
    for (int sy0 = 0; sy0 < det_h && candidates < 1000; ++sy0) {
        for (int sx0 = 0; sx0 < det_w && candidates < 1000; ++sx0) {
            int start = sy0 * det_w + sx0;
            if (!mask[start] || visited[start]) continue;
            ++candidates;

            q.clear();
            q.push_back(start);
            visited[start] = 1;
            std::vector<Pt2f> border;
            size_t head = 0;
            int min_px = sx0, max_px = sx0, min_py = sy0, max_py = sy0;

            while (head < q.size()) {
                int idx = q[head++];
                int cy = idx / det_w;
                int cx = idx - cy * det_w;
                min_px = std::min(min_px, cx);
                max_px = std::max(max_px, cx);
                min_py = std::min(min_py, cy);
                max_py = std::max(max_py, cy);

                bool is_border = (cx == 0 || cy == 0 || cx + 1 == det_w || cy + 1 == det_h);
                for (int dy = -1; dy <= 1; ++dy) {
                    int ny = cy + dy;
                    if (ny < 0 || ny >= det_h) continue;
                    for (int dx = -1; dx <= 1; ++dx) {
                        if (dx == 0 && dy == 0) continue;
                        int nx = cx + dx;
                        if (nx < 0 || nx >= det_w) continue;
                        int nidx = ny * det_w + nx;
                        if (!mask[nidx]) {
                            is_border = true;
                        } else if (!visited[nidx]) {
                            visited[nidx] = 1;
                            q.push_back(nidx);
                        }
                    }
                }
                if (is_border) border.push_back({static_cast<float>(cx), static_cast<float>(cy)});
            }

            if (q.size() < 9 || border.size() < 3) continue;
            auto hull = convex_hull(std::move(border));
            if (hull.size() < 3) continue;

            // Min-area oriented bounding rectangle over hull edges
            float best_area = std::numeric_limits<float>::max();
            float best_ux = 1.0f, best_uy = 0.0f;
            float best_u0 = 0, best_u1 = 0, best_v0 = 0, best_v1 = 0;

            for (size_t i = 0; i < hull.size(); ++i) {
                Pt2f a = hull[i];
                Pt2f b = hull[(i + 1) % hull.size()];
                float dx = b.x - a.x, dy = b.y - a.y;
                float len = std::hypot(dx, dy);
                if (len < 1e-4f) continue;
                float ux = dx / len, uy = dy / len;
                float vx = -uy, vy = ux;
                float u0 = 1e9f, u1 = -1e9f, v0 = 1e9f, v1 = -1e9f;
                for (const auto& p : hull) {
                    float u = p.x * ux + p.y * uy;
                    float v = p.x * vx + p.y * vy;
                    u0 = std::min(u0, u);
                    u1 = std::max(u1, u);
                    v0 = std::min(v0, v);
                    v1 = std::max(v1, v);
                }
                float area = (u1 - u0) * (v1 - v0);
                if (area < best_area) {
                    best_area = area;
                    best_ux = ux; best_uy = uy;
                    best_u0 = u0; best_u1 = u1; best_v0 = v0; best_v1 = v1;
                }
            }

            float rw = best_u1 - best_u0;
            float rh = best_v1 - best_v0;
            if (std::min(rw, rh) < 3.0f) continue;

            // Ensure u is the longer axis (text flow direction) and points right (ux >= 0)
            float ux = best_ux, uy = best_uy;
            float vx = -uy, vy = ux;
            float u0 = best_u0, u1 = best_u1, v0 = best_v0, v1 = best_v1;
            if (rh > rw) {
                std::swap(ux, vx);
                std::swap(uy, vy);
                std::swap(u0, v0);
                std::swap(u1, v1);
                std::swap(rw, rh);
            }
            if (ux < 0.0f) {
                ux = -ux; uy = -uy;
                float nu0 = -u1, nu1 = -u0;
                u0 = nu0; u1 = nu1;
            }
            // Ensure v points downward (vy >= 0) so corners map cleanly to tl, tr, br, bl
            if (vy < 0.0f) {
                vx = -vx; vy = -vy;
                float nv0 = -v1, nv1 = -v0;
                v0 = nv0; v1 = nv1;
            }

            // Box score: mean probability over pixels inside oriented rect
            double sum_p = 0.0;
            int cnt_p = 0;
            int y_lo = std::max(0, min_py), y_hi = std::min(det_h - 1, max_py);
            int x_lo = std::max(0, min_px), x_hi = std::min(det_w - 1, max_px);
            for (int y = y_lo; y <= y_hi; ++y) {
                for (int x = x_lo; x <= x_hi; ++x) {
                    float u = x * ux + y * uy;
                    float v = x * vx + y * vy;
                    if (u >= u0 - 0.5f && u <= u1 + 0.5f && v >= v0 - 0.5f && v <= v1 + 0.5f) {
                        sum_p += pred[y * det_w + x];
                        ++cnt_p;
                    }
                }
            }
            float score = (cnt_p > 0) ? static_cast<float>(sum_p / cnt_p) : 0.0f;
            if (score < box_thresh) continue;

            // Analytical DBNet unclip for oriented rectangle: dist = area * unclip_ratio / perimeter
            // Plus subtle horizontal end-cap safety margin so first/last letters ("PROBABLY", "PLAN") are never clipped.
            float dist = (rw * rh) * unclip_ratio / std::max(1.0f, 2.0f * (rw + rh));
            float h_pad = std::max(dist, dist + std::max(2.5f, 0.22f * rh));
            float eu0 = u0 - h_pad, eu1 = u1 + h_pad;
            float ev0 = v0 - dist, ev1 = v1 + dist;
            if (std::min(eu1 - eu0, ev1 - ev0) < 5.0f) continue;

            auto make_pt = [&](float u, float v) -> Pt2f {
                float dx = u * ux + v * vx;
                float dy = u * uy + v * vy;
                return {std::clamp(dx * sx, 0.0f, static_cast<float>(orig_w - 1)),
                        std::clamp(dy * sy, 0.0f, static_cast<float>(orig_h - 1))};
            };

            DetQuad dq;
            dq.pts[0] = make_pt(eu0, ev0);  // tl
            dq.pts[1] = make_pt(eu1, ev0);  // tr
            dq.pts[2] = make_pt(eu1, ev1);  // br
            dq.pts[3] = make_pt(eu0, ev1);  // bl
            float ang = std::abs(std::atan2(dq.pts[1].y - dq.pts[0].y, dq.pts[1].x - dq.pts[0].x) * 180.0f / kPi);
            dq.angle_deg = std::min(ang, std::abs(180.0f - ang));

            float quad_w = std::hypot(dq.pts[1].x - dq.pts[0].x, dq.pts[1].y - dq.pts[0].y);
            float quad_h = std::hypot(dq.pts[3].x - dq.pts[0].x, dq.pts[3].y - dq.pts[0].y);
            if (quad_w > 3.0f && quad_h > 3.0f) {
                quads.push_back(dq);
            }
        }
    }
    return quads;
}

/** Extract deskewed horizontal BGR strip directly from original image via bilinear quad warp. */
static ImageBGR warp_quad_strip(const ImageBGR& img, const DetQuad& q, float extra_scale = 1.0f) {
    float qw = std::max(std::hypot(q.pts[1].x - q.pts[0].x, q.pts[1].y - q.pts[0].y),
                        std::hypot(q.pts[2].x - q.pts[3].x, q.pts[2].y - q.pts[3].y));
    float qh = std::max(std::hypot(q.pts[3].x - q.pts[0].x, q.pts[3].y - q.pts[0].y),
                        std::hypot(q.pts[2].x - q.pts[1].x, q.pts[2].y - q.pts[1].y));
    int dst_w = std::max(4, static_cast<int>(std::round(qw * extra_scale)));
    int dst_h = std::max(4, static_cast<int>(std::round(qh * extra_scale)));
    bool vertical = (qh / std::max(1.0f, qw) >= 1.5f);

    ImageBGR out;
    out.width = vertical ? dst_h : dst_w;
    out.height = vertical ? dst_w : dst_h;
    out.data.resize(static_cast<size_t>(out.width) * out.height * 3);

    for (int y = 0; y < out.height; ++y) {
        float tv = (out.height > 1) ? (static_cast<float>(y) / static_cast<float>(out.height - 1)) : 0.5f;
        uint8_t* dst = out.row(y);
        for (int x = 0; x < out.width; ++x) {
            float tu = (out.width > 1) ? (static_cast<float>(x) / static_cast<float>(out.width - 1)) : 0.5f;
            // If vertical, rotate 90 deg CCW when mapping into horizontal strip
            float u = vertical ? (1.0f - tv) : tu;
            float v = vertical ? tu : tv;

            float sx = (1 - u) * (1 - v) * q.pts[0].x + u * (1 - v) * q.pts[1].x +
                       u * v * q.pts[2].x + (1 - u) * v * q.pts[3].x;
            float sy = (1 - u) * (1 - v) * q.pts[0].y + u * (1 - v) * q.pts[1].y +
                       u * v * q.pts[2].y + (1 - u) * v * q.pts[3].y;

            int x0 = std::clamp(static_cast<int>(std::floor(sx)), 0, img.width - 1);
            int y0 = std::clamp(static_cast<int>(std::floor(sy)), 0, img.height - 1);
            int x1 = std::min(x0 + 1, img.width - 1);
            int y1 = std::min(y0 + 1, img.height - 1);
            float fx = sx - x0, fy = sy - y0;

            const uint8_t* p00 = img.row(y0) + x0 * 3;
            const uint8_t* p10 = img.row(y0) + x1 * 3;
            const uint8_t* p01 = img.row(y1) + x0 * 3;
            const uint8_t* p11 = img.row(y1) + x1 * 3;
            for (int c = 0; c < 3; ++c) {
                float top = p00[c] + (p10[c] - p00[c]) * fx;
                float bot = p01[c] + (p11[c] - p01[c]) * fx;
                dst[x * 3 + c] = static_cast<uint8_t>(std::clamp(std::round(top + (bot - top) * fy), 0.0f, 255.0f));
            }
        }
    }
    return out;
}

static std::vector<std::pair<std::string, float>> run_rec_batch(
    OrtSessionHandle& sess, const std::vector<std::string>& dict, const std::vector<ImageBGR>& strips,
    int batch_size = 8) {
    std::vector<std::pair<std::string, float>> results(strips.size());
    if (strips.empty()) return results;

    // Sort by aspect ratio to minimize right-padding waste (same trick as RapidOCR)
    std::vector<size_t> order(strips.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](size_t a, size_t b) {
        float ra = static_cast<float>(strips[a].width) / std::max(1, strips[a].height);
        float rb = static_cast<float>(strips[b].width) / std::max(1, strips[b].height);
        return ra < rb;
    });

    constexpr int kRecH = 48;
    auto& ort = OrtRuntime::instance();
    const char* in_names[] = {sess.input_names[0].c_str()};
    const char* out_names[] = {sess.output_names[0].c_str()};

    for (size_t beg = 0; beg < order.size(); beg += batch_size) {
        size_t end = std::min(order.size(), beg + batch_size);
        size_t bs = end - beg;

        float max_ratio = 320.0f / static_cast<float>(kRecH);
        for (size_t k = beg; k < end; ++k) {
            const auto& im = strips[order[k]];
            float r = static_cast<float>(im.width) / std::max(1, im.height);
            max_ratio = std::max(max_ratio, r);
        }
        int max_w = std::min(1600, std::max(320, static_cast<int>(kRecH * max_ratio)));
        size_t plane = static_cast<size_t>(kRecH) * max_w;
        std::vector<float> batch_buf(bs * 3 * plane, 0.0f);

        for (size_t bi = 0; bi < bs; ++bi) {
            const auto& im = strips[order[beg + bi]];
            float r = static_cast<float>(im.width) / std::max(1, im.height);
            int rw = std::clamp(static_cast<int>(std::ceil(kRecH * r)), 1, max_w);
            ImageBGR rs = resize_bgr_bilinear(im, rw, kRecH);

            float* base = batch_buf.data() + bi * 3 * plane;
            for (int y = 0; y < kRecH; ++y) {
                const uint8_t* src = rs.row(y);
                size_t row_off = static_cast<size_t>(y) * max_w;
                for (int x = 0; x < rw; ++x) {
                    base[0 * plane + row_off + x] = (src[x * 3 + 0] / 255.0f - 0.5f) / 0.5f;
                    base[1 * plane + row_off + x] = (src[x * 3 + 1] / 255.0f - 0.5f) / 0.5f;
                    base[2 * plane + row_off + x] = (src[x * 3 + 2] / 255.0f - 0.5f) / 0.5f;
                }
            }
        }

        OrtValue* in_tensor = nullptr;
        OrtValue* out_tensor = nullptr;
        try {
            in_tensor = ort.make_f32_tensor(batch_buf.data(), batch_buf.size(),
                                            {static_cast<int64_t>(bs), 3, kRecH, max_w});
            ort.check(ort.api()->Run(sess.session, nullptr, in_names, &in_tensor, 1, out_names, 1, &out_tensor),
                      "OcrRecRun");
            auto shape = ort.tensor_shape(out_tensor);
            int64_t T = shape[1];
            int64_t C = shape[2];
            float* probs = nullptr;
            ort.check(ort.api()->GetTensorMutableData(out_tensor, reinterpret_cast<void**>(&probs)), "OcrRecData");

            for (size_t bi = 0; bi < bs; ++bi) {
                std::string text;
                double conf_sum = 0.0;
                int conf_cnt = 0;
                int64_t prev_id = -1;
                const float* row_base = probs + static_cast<size_t>(bi) * T * C;
                for (int64_t t = 0; t < T; ++t) {
                    const float* logits = row_base + t * C;
                    int64_t best_id = 0;
                    float best_p = logits[0];
                    for (int64_t c = 1; c < C; ++c) {
                        if (logits[c] > best_p) {
                            best_p = logits[c];
                            best_id = c;
                        }
                    }
                    if (best_id != 0 && best_id != prev_id) {
                        if (static_cast<size_t>(best_id) < dict.size()) {
                            text += dict[static_cast<size_t>(best_id)];
                        }
                        conf_sum += best_p;
                        ++conf_cnt;
                    }
                    prev_id = best_id;
                }
                float mean_conf = (conf_cnt > 0) ? static_cast<float>(conf_sum / conf_cnt) : 0.0f;
                results[order[beg + bi]] = {text, mean_conf};
            }
        } catch (const std::exception& e) {
            std::cerr << "[OCR] Rec error: " << e.what() << "\n";
        }
        if (in_tensor) ort.api()->ReleaseValue(in_tensor);
        if (out_tensor) ort.api()->ReleaseValue(out_tensor);
    }
    return results;
}

// -------------------- Bubble clustering & script assembly --------------------
struct OcrWordBox {
    float x1 = 0, y1 = 0, x2 = 0, y2 = 0;
    std::string text;
    float score = 0.0f;
    bool raw_upper = true;
    float angle_deg = 0.0f;
    bool is_japanese_sfx = false;

    float w() const { return std::max(1.0f, x2 - x1); }
    float h() const { return std::max(1.0f, y2 - y1); }
    float cx() const { return (x1 + x2) * 0.5f; }
    float cy() const { return (y1 + y2) * 0.5f; }
};

static bool is_raw_noise(const OcrWordBox& box) {
    std::string txt = trim_str(box.text);
    if (txt.empty()) return true;
    if (box.is_japanese_sfx) return box.score < 0.55f;
    if (is_credit_text(txt)) return true;
    if (txt == "?!" || txt == "!?" || txt == "!!" || txt == "!!!" || txt == "..." || txt == "…") {
        return box.score < 0.65f;
    }
    std::string alpha;
    for (unsigned char c : txt) {
        if (std::isalpha(c)) alpha.push_back(static_cast<char>(c));
    }
    if (alpha.empty()) return true;
    if (box.score < 0.62f) return true;
    if (alpha.size() == 1) {
        char u = static_cast<char>(std::toupper(static_cast<unsigned char>(alpha[0])));
        if (u != 'I' && u != 'A') return true;
        if (box.score < 0.90f) return true;
    }
    return false;
}

static std::vector<OcrWordBox> run_raw_ocr(const ImageBGR& image_bgr) {
    std::vector<OcrWordBox> out;
    if (image_bgr.empty() || !init_local_ocr()) return out;

    const int orig_w = image_bgr.width;
    const int orig_h = image_bgr.height;
    const int max_side = std::max(orig_w, orig_h);
    // Hardware-adaptive OCR resolution: potato PCs cap at 1440px (~2x faster, ~45% less peak RAM);
    // balanced/high PCs run full 1.6x / 1900px for razor-sharp tiny furigana/edge lettering.
    const bool low_pc = (sysinfo().tier == PerfTier::Low);
    const float max_cap = low_pc ? 1440.0f : 1900.0f;
    const float target_s = low_pc ? 1.35f : 1.6f;
    float scale = (max_side > 1180) ? std::min(target_s, max_cap / static_cast<float>(max_side)) : target_s;
    scale = std::max(1.0f, scale);

    int det_w = std::max(32, static_cast<int>(std::round((orig_w * scale) / 32.0f)) * 32);
    int det_h = std::max(32, static_cast<int>(std::round((orig_h * scale) / 32.0f)) * 32);
    ImageBGR det_img = resize_bgr_bilinear(image_bgr, det_w, det_h);

    const size_t plane = static_cast<size_t>(det_w) * det_h;
    std::vector<float> det_buf(3 * plane);
    for (int y = 0; y < det_h; ++y) {
        const uint8_t* row = det_img.row(y);
        size_t ro = static_cast<size_t>(y) * det_w;
        for (int x = 0; x < det_w; ++x) {
            det_buf[0 * plane + ro + x] = (row[x * 3 + 0] / 255.0f - 0.5f) / 0.5f;
            det_buf[1 * plane + ro + x] = (row[x * 3 + 1] / 255.0f - 0.5f) / 0.5f;
            det_buf[2 * plane + ro + x] = (row[x * 3 + 2] / 255.0f - 0.5f) / 0.5f;
        }
    }

    auto& ort = OrtRuntime::instance();
    std::vector<DetQuad> quads;
    OrtValue* in_t = nullptr;
    OrtValue* out_t = nullptr;
    try {
        in_t = ort.make_f32_tensor(det_buf.data(), det_buf.size(), {1, 3, det_h, det_w});
        const char* in_names[] = {g_det_sess->input_names[0].c_str()};
        const char* out_names[] = {g_det_sess->output_names[0].c_str()};
        ort.check(ort.api()->Run(g_det_sess->session, nullptr, in_names, &in_t, 1, out_names, 1, &out_t), "OcrDetRun");
        float* pred = nullptr;
        ort.check(ort.api()->GetTensorMutableData(out_t, reinterpret_cast<void**>(&pred)), "OcrDetData");
        quads = db_postprocess(pred, det_w, det_h, orig_w, orig_h, 0.30f, 0.43f, 1.72f);
    } catch (const std::exception& e) {
        std::cerr << "[OCR] Det error: " << e.what() << "\n";
    }
    if (in_t) ort.api()->ReleaseValue(in_t);
    if (out_t) ort.api()->ReleaseValue(out_t);

    if (quads.empty()) return out;

    // Warp all strips once and run batched EN recognition
    std::vector<ImageBGR> strips;
    strips.reserve(quads.size());
    for (const auto& q : quads) strips.push_back(warp_quad_strip(image_bgr, q, 1.0f));
    auto en_res = run_rec_batch(*g_en_rec_sess, g_en_dict, strips, 8);

    // Lazy-loaded multilingual server recognizer (loaded on demand only if uncertain strips appear)
    auto ensure_ch_rec = [&]() -> bool {
        if (g_ch_rec_sess) return true;
        std::lock_guard<std::mutex> lk(g_ch_mu);
        if (g_ch_rec_sess) return true;
        if (g_ch_attempted) return false;
        g_ch_attempted = true;
        fs::path ch_rec_path = find_resource({
            "models/ocr/ch_PP-OCRv5_rec_server.onnx",
            "backend/.venv/Lib/site-packages/rapidocr/models/ch_PP-OCRv5_rec_server.onnx",
        });
        fs::path ch_dict_path = find_resource({"assets/ch_dict.txt", "cpp/assets/ch_dict.txt"});
        if (ch_rec_path.empty() || ch_dict_path.empty()) return false;
        if (!load_ctc_dict(ch_dict_path, g_ch_dict)) return false;
        try {
            const int threads = ort_threads(4);
            g_ch_rec_sess = OrtRuntime::instance().create_session(ch_rec_path.string(), threads, /*light_opt=*/true);
            return static_cast<bool>(g_ch_rec_sess);
        } catch (...) {
            return false;
        }
    };

    // Collect uncertain strips for multilingual server second-opinion (also catches Japanese Katakana SFX!)
    std::vector<size_t> refine_indices;
    std::vector<ImageBGR> refine_strips;
    for (size_t i = 0; i < quads.size(); ++i) {
        std::string raw = trim_str(en_res[i].first);
        float sc = en_res[i].second;
        if (sc >= 0.35f && !raw.empty()) {
            std::string cleaned = clean_line_text(raw);
            if (sc < 0.85f || english_quality(cleaned) < 1.0f) {
                refine_indices.push_back(i);
                refine_strips.push_back(warp_quad_strip(image_bgr, quads[i], 1.6f));
            }
        }
    }

    std::vector<std::pair<std::string, float>> srv_res;
    if (!refine_strips.empty() && ensure_ch_rec()) {
        srv_res = run_rec_batch(*g_ch_rec_sess, g_ch_dict, refine_strips, 4);
    }
    std::unordered_map<size_t, std::pair<std::string, float>> srv_map;
    for (size_t k = 0; k < srv_res.size(); ++k) srv_map[refine_indices[k]] = srv_res[k];

    for (size_t i = 0; i < quads.size(); ++i) {
        std::string raw = trim_str(en_res[i].first);
        float sc = en_res[i].second;
        bool is_ja = false;

        auto sit = srv_map.find(i);
        if (sit != srv_map.end()) {
            const std::string& alt = trim_str(sit->second.first);
            float alt_sc = sit->second.second;
            if (has_japanese_kana(alt) && alt_sc >= 0.70f && ja_sfx_cue(alt).has_value()) {
                raw = alt;
                sc = alt_sc;
                is_ja = true;
            } else if (!alt.empty() && !has_non_latin_cjk(alt)) {
                float q_orig = english_quality(clean_line_text(raw));
                float q_alt = english_quality(clean_line_text(alt));
                if ((q_alt > q_orig && alt_sc >= 0.72f) || (q_alt >= q_orig && alt_sc > sc + 0.04f)) {
                    raw = alt;
                    sc = alt_sc;
                }
            }
        }

        const auto& q = quads[i];
        float x1 = std::min({q.pts[0].x, q.pts[1].x, q.pts[2].x, q.pts[3].x});
        float y1 = std::min({q.pts[0].y, q.pts[1].y, q.pts[2].y, q.pts[3].y});
        float x2 = std::max({q.pts[0].x, q.pts[1].x, q.pts[2].x, q.pts[3].x});
        float y2 = std::max({q.pts[0].y, q.pts[1].y, q.pts[2].y, q.pts[3].y});

        OcrWordBox wb{x1, y1, x2, y2, raw, sc, is_mostly_upper(raw), q.angle_deg, is_ja};
        if (is_raw_noise(wb)) continue;
        wb.text = clean_line_text(wb.text);
        if (!wb.text.empty()) out.push_back(std::move(wb));
    }
    return out;
}

static float white_ratio_box(const ImageGray& gray, float x1, float y1, float x2, float y2) {
    int pad = 5;
    int rx1 = std::max(0, static_cast<int>(x1) - pad);
    int ry1 = std::max(0, static_cast<int>(y1) - pad);
    int rx2 = std::min(gray.width, static_cast<int>(x2) + pad);
    int ry2 = std::min(gray.height, static_cast<int>(y2) + pad);
    if (rx2 <= rx1 || ry2 <= ry1) return 0.0f;
    int white = 0, total = (rx2 - rx1) * (ry2 - ry1);
    for (int y = ry1; y < ry2; ++y) {
        const uint8_t* r = gray.row(y);
        for (int x = rx1; x < rx2; ++x) {
            if (r[x] > 205) ++white;
        }
    }
    return static_cast<float>(white) / static_cast<float>(total);
}

static bool has_dark_divider(const ImageGray& gray, const OcrWordBox& a, const OcrWordBox& b) {
    const auto& top = (a.cy() <= b.cy()) ? a : b;
    const auto& bot = (a.cy() <= b.cy()) ? b : a;
    int y0 = static_cast<int>(std::round(top.y2));
    int y1 = static_cast<int>(std::round(bot.y1));
    if (y1 - y0 < 4) return false;
    int x0 = std::max(0, static_cast<int>(std::round(std::max(top.x1, bot.x1))));
    int x1 = std::min(gray.width, static_cast<int>(std::round(std::min(top.x2, bot.x2))));
    if (x1 - x0 < 35) return false;
    int run = 0;
    for (int y = std::max(0, y0); y < std::min(gray.height, y1); ++y) {
        const uint8_t* r = gray.row(y);
        int dark = 0;
        for (int x = x0; x < x1; ++x) {
            if (r[x] < 75) ++dark;
        }
        if (static_cast<float>(dark) / static_cast<float>(x1 - x0) > 0.88f) {
            if (++run >= 2) return true;
        } else {
            run = 0;
        }
    }
    return false;
}

static bool has_vertical_gutter(const ImageGray& gray, const OcrWordBox& a, const OcrWordBox& b) {
    const auto& left = (a.cx() <= b.cx()) ? a : b;
    const auto& right = (a.cx() <= b.cx()) ? b : a;
    int x0 = std::max(0, static_cast<int>(std::round(left.x2)));
    int x1 = std::min(gray.width, static_cast<int>(std::round(right.x1)));
    if (x1 - x0 < 3) return false;
    int y0 = std::max(0, static_cast<int>(std::round(std::min(left.y1, right.y1))) - 10);
    int y1 = std::min(gray.height, static_cast<int>(std::round(std::max(left.y2, right.y2))) + 10);
    if (y1 - y0 < 12) return false;
    for (int x = x0; x < x1; ++x) {
        int dark = 0;
        for (int y = y0; y < y1; ++y) {
            if (gray.row(y)[x] < 85) ++dark;
        }
        if (static_cast<float>(dark) / static_cast<float>(y1 - y0) > 0.78f) return true;
    }
    return false;
}

static std::vector<std::vector<OcrWordBox>> cluster_bubbles(const std::vector<OcrWordBox>& boxes,
                                                            const ImageGray& gray) {
    int n = static_cast<int>(boxes.size());
    if (n <= 1) return boxes.empty() ? std::vector<std::vector<OcrWordBox>>{} : std::vector<std::vector<OcrWordBox>>{boxes};
    std::vector<int> parent(n);
    std::iota(parent.begin(), parent.end(), 0);
    auto find = [&](int x) {
        while (parent[x] != x) {
            parent[x] = parent[parent[x]];
            x = parent[x];
        }
        return x;
    };
    auto unite = [&](int a, int b) {
        int ra = find(a), rb = find(b);
        if (ra != rb) parent[ra] = rb;
    };

    for (int i = 0; i < n; ++i) {
        const auto& a = boxes[i];
        for (int j = i + 1; j < n; ++j) {
            const auto& b = boxes[j];
            if (a.is_japanese_sfx != b.is_japanese_sfx) continue;
            if (std::abs(a.angle_deg - b.angle_deg) > 15.0f) continue;
            if (std::max(a.h(), b.h()) / std::max(1.0f, std::min(a.h(), b.h())) > 2.1f) continue;

            float x_overlap = std::min(a.x2, b.x2) - std::max(a.x1, b.x1);
            float min_w = std::min(a.w(), b.w());
            bool close_x = (x_overlap >= 0.15f * min_w) || (std::abs(a.cx() - b.cx()) <= 0.45f * std::max(a.w(), b.w()));
            float v_gap = std::max(a.y1, b.y1) - std::min(a.y2, b.y2);
            if (close_x && -0.45f * std::min(a.h(), b.h()) <= v_gap && v_gap <= 1.2f * std::max(a.h(), b.h())) {
                if (!has_dark_divider(gray, a, b)) {
                    unite(i, j);
                    continue;
                }
            }
            float y_overlap = std::min(a.y2, b.y2) - std::max(a.y1, b.y1);
            float h_gap = std::max(a.x1, b.x1) - std::min(a.x2, b.x2);
            if (y_overlap >= 0.55f * std::min(a.h(), b.h()) && 0.0f <= h_gap && h_gap <= 0.55f * std::max(a.h(), b.h())) {
                if (!has_vertical_gutter(gray, a, b)) {
                    unite(i, j);
                }
            }
        }
    }

    std::unordered_map<int, std::vector<OcrWordBox>> groups;
    for (int i = 0; i < n; ++i) groups[find(i)].push_back(boxes[i]);
    std::vector<std::vector<OcrWordBox>> out;
    out.reserve(groups.size());
    for (auto& [_, g] : groups) out.push_back(std::move(g));
    return out;
}

static std::vector<OcrWordBox> sort_bubble_boxes(std::vector<OcrWordBox> grp) {
    if (grp.size() <= 1) return grp;
    std::sort(grp.begin(), grp.end(), [](const OcrWordBox& a, const OcrWordBox& b) { return a.cy() < b.cy(); });
    std::vector<std::vector<OcrWordBox>> rows;
    rows.push_back({grp[0]});
    for (size_t i = 1; i < grp.size(); ++i) {
        const auto& ref = rows.back()[0];
        if (std::abs(grp[i].cy() - ref.cy()) <= 0.48f * std::min(grp[i].h(), ref.h())) {
            rows.back().push_back(grp[i]);
        } else {
            rows.push_back({grp[i]});
        }
    }
    std::vector<OcrWordBox> out;
    for (auto& row : rows) {
        std::sort(row.begin(), row.end(), [](const OcrWordBox& a, const OcrWordBox& b) { return a.x1 < b.x1; });
        out.insert(out.end(), row.begin(), row.end());
    }
    return out;
}

static std::string join_bubble_lines(const std::vector<OcrWordBox>& grp) {
    auto ordered = sort_bubble_boxes(grp);
    std::vector<std::string> lines;
    for (const auto& b : ordered) {
        std::string t = trim_str(b.text);
        if (!t.empty()) lines.push_back(t);
    }
    if (lines.empty()) return "";
    std::string out = lines[0];
    for (size_t i = 1; i < lines.size(); ++i) {
        const std::string& nxt = lines[i];
        bool ends_single_dash = !out.empty() && out.back() == '-' && (out.size() < 2 || out[out.size() - 2] != '-');
        if (ends_single_dash) {
            size_t lp = out.size() - 1;
            while (lp > 0 && std::isalpha(static_cast<unsigned char>(out[lp - 1]))) --lp;
            std::string left_w = out.substr(lp, out.size() - 1 - lp);
            size_t rp = 0;
            while (rp < nxt.size() && std::isalpha(static_cast<unsigned char>(nxt[rp]))) ++rp;
            std::string right_w = nxt.substr(0, rp);
            if (!left_w.empty() && !right_w.empty()) {
                std::string comb = to_lower_ascii(left_w + right_w);
                std::string rw_low = to_lower_ascii(right_w);
                static const std::unordered_set<std::string> kSuf = {
                    "ing", "ed", "er", "ers", "ly", "ness", "tion", "sion", "ment",
                    "able", "ible", "ful", "less", "ous", "est", "ies", "ied", "s", "es"
                };
                if (g_word_cost.count(comb) || kSuf.count(rw_low)) {
                    out.pop_back();
                    out += nxt;
                    continue;
                }
            }
            out += nxt;
        } else {
            // Also repair line-wrapped split words where OCR missed the trailing hyphen (e.g. "OVER" + "WHELMING", "PARRY" + "ING")
            size_t lp = out.size();
            while (lp > 0 && std::isalpha(static_cast<unsigned char>(out[lp - 1]))) --lp;
            std::string left_w = out.substr(lp);
            size_t rp = 0;
            while (rp < nxt.size() && std::isalpha(static_cast<unsigned char>(nxt[rp]))) ++rp;
            std::string right_w = nxt.substr(0, rp);
            if (left_w.size() >= 2 && right_w.size() >= 2) {
                std::string rw_low = to_lower_ascii(right_w);
                std::string comb = to_lower_ascii(left_w + right_w);
                if (!g_word_cost.count(rw_low) && g_word_cost.count(comb)) {
                    out += nxt;
                    continue;
                }
            }
            out += " " + nxt;
        }
    }
    // Remove space before punctuation [?!.,]
    std::string clean;
    clean.reserve(out.size());
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i] == ' ' && i + 1 < out.size() &&
            (out[i + 1] == '?' || out[i + 1] == '!' || out[i + 1] == '.' || out[i + 1] == ',')) {
            continue;
        }
        clean.push_back(out[i]);
    }
    return join_ws(split_ws(clean));
}

struct SfxCheck {
    bool is_sfx = false;
    std::optional<std::string> cue;
    std::string source = "written";
};

static SfxCheck is_written_sfx(const std::vector<OcrWordBox>& grp, const DetectedBox& bx, const std::string& joined,
                               const ImageGray& gray) {
    for (const auto& b : grp) {
        if (b.is_japanese_sfx) return {true, ja_sfx_cue(joined).value_or("heavy_impact"), "japanese"};
    }
    if (has_japanese_kana(joined)) return {true, ja_sfx_cue(joined).value_or("heavy_impact"), "japanese"};

    std::string clean;
    for (unsigned char c : joined) {
        if (std::isalpha(c) || c == '-') clean.push_back(static_cast<char>(std::tolower(c)));
    }
    std::vector<std::string> words;
    for (const auto& tok : split_ws(joined)) {
        std::string w;
        for (unsigned char c : tok) {
            if (std::isalpha(c) || c == '-') w.push_back(static_cast<char>(std::tolower(c)));
        }
        if (!w.empty()) words.push_back(w);
    }
    if (words.empty()) return {};

    if (words.size() == 1 && real_short_dialogue().count(words[0])) return {};

    if (words.size() <= 2) {
        bool all_sfx = std::all_of(words.begin(), words.end(), [](const std::string& w) { return sfx_words().count(w) > 0; });
        if (sfx_words().count(clean) || all_sfx) {
            return {true, sfx_cue_for(joined).value_or("heavy_impact"), "written"};
        }
        // Stretched onomatopoeia (3+ identical consecutive letters like YAAAAAAH, HWOOOO)
        if (words.size() == 1) {
            for (size_t i = 2; i < clean.size(); ++i) {
                if (clean[i] == clean[i - 1] && clean[i] == clean[i - 2]) {
                    return {true, sfx_cue_for(joined).value_or("wind_whoosh"), "written"};
                }
            }
        }
    }

    float avg_angle = 0.0f;
    for (const auto& b : grp) avg_angle += b.angle_deg;
    avg_angle /= std::max<size_t>(1, grp.size());
    float white = white_ratio_box(gray, bx.x1, bx.y1, bx.x2, bx.y2);
    if (avg_angle >= 12.0f && words.size() <= 2) {
        auto cue = sfx_cue_for(joined);
        if (cue.has_value() || white < 0.72f || english_quality(joined) < 1.0f) {
            return {true, cue.value_or("heavy_impact"), "written"};
        }
    }
    return {};
}

static bool is_irrelevant_cluster(const std::vector<OcrWordBox>& grp, const DetectedBox& bx, const std::string& joined,
                                  const ImageGray& gray, bool page_is_upper,
                                  const std::unordered_set<std::string>& page_proper_names) {
    bool has_alpha = std::any_of(joined.begin(), joined.end(), [](unsigned char c) { return std::isalpha(c); });
    if (!has_alpha || is_credit_text(joined)) return true;

    std::vector<std::string> words;
    for (const auto& tok : split_ws(joined)) {
        std::string w;
        for (unsigned char c : tok) {
            if (std::isalpha(c) || c == '\'') w.push_back(static_cast<char>(std::tolower(c)));
        }
        if (!w.empty()) words.push_back(w);
    }
    if (words.empty()) return true;

    float avg_score = 0.0f;
    for (const auto& b : grp) avg_score += b.score;
    avg_score /= static_cast<float>(grp.size());
    float white = white_ratio_box(gray, bx.x1, bx.y1, bx.x2, bx.y2);

    auto is_real = [&](const std::string& w) {
        size_t ap = w.find('\'');
        std::string base = (ap == std::string::npos) ? w : w.substr(0, ap);
        return g_word_cost.count(base) > 0 || real_short_dialogue().count(base) > 0 || page_proper_names.count(base) > 0;
    };
    int real_cnt = 0;
    for (const auto& w : words) if (is_real(w)) ++real_cnt;
    float real_ratio = static_cast<float>(real_cnt) / static_cast<float>(words.size());

    if (words.size() <= 4 && (real_ratio < 0.50f || (real_ratio <= 0.50f && white < 0.72f))) {
        bool is_name_shout = (words.size() == 1 && white >= 0.65f && avg_score >= 0.92f && words[0].size() >= 3);
        if (!is_name_shout) return true;
    }

    if (words.size() == 1) {
        const auto& w0 = words[0];
        const auto& b0 = grp[0];
        if (!b0.raw_upper && page_is_upper && avg_score < 0.94f && !real_short_dialogue().count(w0)) return true;
        if (w0.size() <= 3 && !real_short_dialogue().count(w0) && !page_proper_names.count(w0)) return true;
        if (white < 0.50f && !real_short_dialogue().count(w0) && !page_proper_names.count(w0) && avg_score < 0.95f) {
            return true;
        }
    }
    return false;
}

static std::unordered_set<std::string> extract_page_proper_names(const std::vector<std::vector<OcrWordBox>>& clusters) {
    std::unordered_set<std::string> names;
    for (const auto& grp : clusters) {
        std::string joined = join_bubble_lines(grp);
        if (has_japanese_kana(joined)) continue;
        std::vector<std::string> words;
        for (const auto& tok : split_ws(joined)) {
            std::string w;
            for (unsigned char c : tok) {
                if (std::isalpha(c) || c == '\'') w.push_back(static_cast<char>(std::tolower(c)));
            }
            if (!w.empty()) words.push_back(w);
        }
        if (words.size() < 3) continue;
        int hits = 0;
        for (const auto& w : words) {
            size_t ap = w.find('\'');
            std::string base = (ap == std::string::npos) ? w : w.substr(0, ap);
            if (g_word_cost.count(base)) ++hits;
        }
        if (static_cast<float>(hits) / static_cast<float>(words.size()) < 0.55f) continue;
        for (const auto& w : words) {
            size_t ap = w.find('\'');
            std::string base = (ap == std::string::npos) ? w : w.substr(0, ap);
            if (base.size() >= 3 && !g_word_cost.count(base) && !sfx_words().count(base)) {
                names.insert(base);
            }
        }
    }
    return names;
}

struct EmotionInfo {
    std::string emotion;
    double intensity;
    std::string delivery;
};

static EmotionInfo infer_emotion(const std::string& text, float rel_h, const std::string& line_type,
                                 const std::optional<std::string>& visual_emo) {
    if (line_type == "narration") return {"dramatic", 0.45, "clear, measured narrator voice"};
    double boost = (rel_h >= 1.55f) ? 0.12 : 0.0;
    auto clamp2 = [](double v) { return std::round(std::min(1.0, v) * 100.0) / 100.0; };
    if (text.find("?!") != std::string::npos || text.find("!?") != std::string::npos) {
        return {"shocked", clamp2(0.84 + boost), "urgent, incredulous, raising voice"};
    }
    if (text.find("!!") != std::string::npos) {
        return {"furious", clamp2(0.88 + boost), "loud, intense, forceful"};
    }
    if (!text.empty() && text.back() == '!') {
        std::string emo = "excited";
        if (visual_emo && (*visual_emo == "furious" || *visual_emo == "happy" || *visual_emo == "shocked" ||
                           *visual_emo == "excited")) {
            emo = *visual_emo;
        }
        return {emo, clamp2(0.72 + boost), "energetic, emphatic"};
    }
    if (!text.empty() && text.back() == '?') {
        return {"curious", clamp2(0.50 + boost), "questioning, rising inflection"};
    }
    if (text.find("...") != std::string::npos) {
        return {"tense", clamp2(0.48 + boost), "slow, hushed, trailing off"};
    }
    if (rel_h >= 1.55f) return {"dramatic", 0.78, "bold, commanding emphasis"};
    if (visual_emo) return {*visual_emo, 0.58, "expressive, " + *visual_emo + " tone"};
    return {"determined", 0.52, "clear, steady conversational pace"};
}

class SpeakerTracker {
public:
    int male_count = 0;
    int female_count = 0;
    std::optional<std::string> last_speaker;
    std::string last_archetype;
    std::string last_gender = "neutral";
    bool last_ended_ellipsis = false;
    std::string last_ambience = "quiet_indoor";

    std::pair<std::string, std::string> next_for(const std::string& gender, const std::string& age_group,
                                                 const std::string& archetype) {
        if (gender == "female") {
            int slot = (female_count++ % 3) + 1;
            std::string label = "Female Voice " + std::to_string(slot);
            std::string base = (age_group == "adult") ? "adult woman" : "teenage girl";
            if (slot == 1) return {label, base + ", bright and expressive"};
            if (slot == 2) return {label, base + ", calm and determined"};
            return {label, std::string(age_group == "elder" ? "elderly woman" : "young woman") + ", bold and assertive"};
        }
        if (gender == "male") {
            int slot = (male_count++ % 3) + 1;
            std::string label = "Male Voice " + std::to_string(slot);
            if (age_group == "adult") {
                if (slot == 1) return {label, "adult man, firm and commanding"};
                if (slot == 2) return {label, "adult man, deep and serious"};
                return {label, "adult man, gruff and intense"};
            }
            if (age_group == "elder") return {label, "elderly man, wise and gravelly"};
            if (slot == 1) return {label, "teenage boy, energetic and intense"};
            if (slot == 2) return {label, "teenage boy, cool and composed"};
            return {label, "young man, earnest and strong"};
        }
        return {"Narrator", archetype.empty() ? "calm dramatic narrator" : archetype};
    }

    std::pair<std::string, std::string> pick_for_panel(const PanelVisualTraits& traits, const std::string& first_text) {
        std::string trimmed = trim_str(first_text);
        bool starts_cont = trimmed.rfind("...", 0) == 0;
        if (last_speaker && *last_speaker != "Narrator") {
            if (traits.gender == "neutral" && traits.available) {
                if (starts_cont || split_ws(trimmed).size() <= 2) return {*last_speaker, last_archetype};
                return {"Narrator", "calm dramatic narrator"};
            }
            if ((last_ended_ellipsis || starts_cont) && traits.gender == last_gender) {
                return {*last_speaker, last_archetype};
            }
        }
        if (traits.gender == "neutral") return {"Narrator", "calm dramatic narrator"};
        return next_for(traits.gender, traits.age_group, traits.archetype());
    }

    std::pair<std::string, std::string> pick_distinct_in_panel(const PanelVisualTraits& traits,
                                                               const std::string& current_speaker) {
        if (traits.gender == "neutral") return {current_speaker, last_archetype};
        auto p = next_for(traits.gender, traits.age_group, traits.archetype());
        if (p.first == current_speaker) p = next_for(traits.gender, traits.age_group, traits.archetype());
        return p;
    }

    void record(const std::string& speaker, const std::string& archetype, const std::string& gender,
                const std::string& text) {
        last_speaker = speaker;
        last_archetype = archetype;
        if (gender == "male" || gender == "female") last_gender = gender;
        std::string t = trim_str(text);
        last_ended_ellipsis = t.size() >= 3 && t.substr(t.size() - 3) == "...";
    }
};

static ImageBGR bubble_subregion_crop(const ImageBGR& page_bgr, const std::vector<int>& panel_bbox,
                                      const DetectedBox& bx) {
    int px1 = panel_bbox[0], py1 = panel_bbox[1], px2 = panel_bbox[2], py2 = panel_bbox[3];
    int pw = std::max(1, px2 - px1), ph = std::max(1, py2 - py1);
    float bcx = (bx.x1 + bx.x2) * 0.5f, bcy = (bx.y1 + bx.y2) * 0.5f;
    if (ph >= pw) {
        int mid_y = (py1 + py2) / 2;
        return (bcy < mid_y) ? crop_bgr(page_bgr, px1, py1, px2, mid_y) : crop_bgr(page_bgr, px1, mid_y, px2, py2);
    }
    int mid_x = (px1 + px2) / 2;
    return (bcx < mid_x) ? crop_bgr(page_bgr, px1, py1, mid_x, py2) : crop_bgr(page_bgr, mid_x, py1, px2, py2);
}

static bool bubbles_far_apart(const DetectedBox& a, const DetectedBox& b, const std::vector<int>& panel_bbox) {
    float pw = std::max(1.0f, static_cast<float>(panel_bbox[2] - panel_bbox[0]));
    float ph = std::max(1.0f, static_cast<float>(panel_bbox[3] - panel_bbox[1]));
    float dx = std::abs((a.x1 + a.x2) * 0.5f - (b.x1 + b.x2) * 0.5f) / pw;
    float dy = std::abs((a.y1 + a.y2) * 0.5f - (b.y1 + b.y2) * 0.5f) / ph;
    return std::max(dx, dy) >= 0.38f;
}

struct ClusterEntry {
    DetectedBox box;
    std::vector<OcrWordBox> grp;
};

static PanelScript build_panel_script(const std::vector<ClusterEntry>& clusters, const ImageBGR& page_bgr,
                                      const ImageGray& gray, const std::vector<int>& panel_bbox, int panel_index,
                                      const std::string& direction, bool page_is_upper,
                                      const std::unordered_set<std::string>& page_proper_names, float median_h,
                                      SpeakerTracker& tracker, const PanelVisualTraits* page_traits) {
    // Order clusters with XY-Cut using index tagged in confidence field so we map back unambiguously
    std::vector<DetectedBox> boxes;
    boxes.reserve(clusters.size());
    for (size_t i = 0; i < clusters.size(); ++i) {
        DetectedBox b = clusters[i].box;
        b.confidence = static_cast<float>(i);
        boxes.push_back(b);
    }
    auto ordered = boxes.empty() ? std::vector<DetectedBox>{} : xy_cut_order(boxes, direction);

    struct SpokenBubble {
        DetectedBox box;
        std::vector<OcrWordBox> grp;
        std::string joined;
        bool is_narr;
    };
    std::vector<SpokenBubble> spoken;
    std::vector<SfxEvent> sfx_events;
    std::unordered_set<std::string> seen_cues;

    for (const auto& b : ordered) {
        size_t cid = static_cast<size_t>(std::round(b.confidence));
        if (cid >= clusters.size()) continue;
        const auto& grp = clusters[cid].grp;
        std::string joined = join_bubble_lines(grp);
        if (joined.empty() || is_credit_text(joined)) continue;

        auto sfx = is_written_sfx(grp, b, joined, gray);
        if (sfx.is_sfx) {
            if (sfx.cue && !seen_cues.count(*sfx.cue)) {
                seen_cues.insert(*sfx.cue);
                sfx_events.push_back({joined, *sfx.cue, sfx.source});
            }
            continue;
        }
        if (is_irrelevant_cluster(grp, b, joined, gray, page_is_upper, page_proper_names)) continue;
        spoken.push_back({b, grp, joined, is_narration_text(joined)});
    }

    bool has_dialogue = std::any_of(spoken.begin(), spoken.end(), [](const SpokenBubble& sb) { return !sb.is_narr; });
    PanelVisualTraits traits;
    if (has_dialogue) {
        ImageBGR panel_crop = crop_bgr(page_bgr, panel_bbox[0], panel_bbox[1], panel_bbox[2], panel_bbox[3]);
        traits = analyze_panel_visuals(panel_crop);
    } else if (page_traits) {
        traits = *page_traits;
    }

    if (sfx_events.empty() && traits.scene_sfx_cue && traits.scene_sfx_label) {
        sfx_events.push_back({*traits.scene_sfx_label, *traits.scene_sfx_cue, "scene"});
    }

    std::string ambience = traits.scene_ambience;
    if (ambience == "quiet_indoor" && tracker.last_ambience != "quiet_indoor" && traits.solo_score > 0.65f) {
        ambience = tracker.last_ambience;
    } else {
        tracker.last_ambience = ambience;
    }

    PanelScript ps;
    ps.panel_index = panel_index;
    ps.panel_ambience = ambience;
    ps.sfx_events = std::move(sfx_events);

    if (spoken.empty()) {
        ps.panel_mood = ps.sfx_events.empty() ? "quiet" : "dramatic";
        return ps;
    }

    std::optional<std::string> panel_speaker;
    std::string panel_archetype;
    std::string panel_gender = traits.gender;
    std::optional<DetectedBox> prev_dialogue_box;
    std::optional<std::string> first_cue = ps.sfx_events.empty() ? std::nullopt : std::optional<std::string>(ps.sfx_events[0].cue);

    for (size_t idx = 0; idx < spoken.size(); ++idx) {
        const auto& sb = spoken[idx];
        std::string clean_joined = sb.joined;
        if (sb.is_narr) {
            size_t p = 0;
            while (p < clean_joined.size() && (clean_joined[p] == '*' || clean_joined[p] == ' ' || clean_joined[p] == '-')) ++p;
            if (p > 0 && p < clean_joined.size()) clean_joined = clean_joined.substr(p);
        }
        std::string natural = to_natural_case(clean_joined);
        float avg_h = 0.0f;
        for (const auto& wb : sb.grp) avg_h += wb.h();
        avg_h /= std::max<size_t>(1, sb.grp.size());
        float rel_h = avg_h / std::max(1.0f, median_h);

        std::string ltype = "dialogue";
        std::string speaker, archetype;
        std::optional<std::string> emo_hint;

        if (sb.is_narr) {
            ltype = "narration";
            speaker = "Narrator";
            archetype = "calm adult narrator";
        } else {
            if (!panel_speaker) {
                PanelVisualTraits use_traits = traits;
                if (!traits.single_character() && spoken.size() > 1) {
                    auto sub = analyze_panel_visuals(bubble_subregion_crop(page_bgr, panel_bbox, sb.box));
                    if (sub.gender != "neutral") use_traits = sub;
                }
                auto picked = tracker.pick_for_panel(use_traits, natural);
                panel_speaker = picked.first;
                panel_archetype = picked.second;
                panel_gender = use_traits.gender;
                speaker = *panel_speaker;
                archetype = panel_archetype;
                emo_hint = use_traits.visual_emotion;
            } else if (!traits.single_character() && prev_dialogue_box &&
                       bubbles_far_apart(*prev_dialogue_box, sb.box, panel_bbox)) {
                auto sub = analyze_panel_visuals(bubble_subregion_crop(page_bgr, panel_bbox, sb.box));
                PanelVisualTraits use_traits = (sub.gender != "neutral") ? sub : traits;
                auto picked = tracker.pick_distinct_in_panel(use_traits, *panel_speaker);
                panel_speaker = picked.first;
                panel_archetype = picked.second;
                panel_gender = use_traits.gender;
                speaker = *panel_speaker;
                archetype = panel_archetype;
                emo_hint = use_traits.visual_emotion;
            } else {
                speaker = *panel_speaker;
                archetype = panel_archetype;
                emo_hint = traits.visual_emotion;
            }
            ltype = (speaker == "Narrator") ? "narration" : "dialogue";
            prev_dialogue_box = sb.box;
            tracker.record(speaker, archetype, panel_gender, natural);
        }

        auto emo = infer_emotion(natural, rel_h, ltype, emo_hint);
        ScriptLine sl;
        sl.speaker = speaker;
        sl.speaker_archetype = archetype;
        sl.type = ltype;
        sl.text = natural;
        sl.emotion = emo.emotion;
        sl.intensity = emo.intensity;
        sl.delivery = emo.delivery;
        if (idx == 0 && first_cue) sl.sfx_cue = *first_cue;
        ps.lines.push_back(std::move(sl));
    }

    ps.panel_mood = ps.lines.empty() ? "quiet" : ps.lines[0].emotion;
    return ps;
}

}  // namespace

bool init_local_ocr() {
    std::lock_guard<std::mutex> lk(g_ocr_mu);
    if (g_det_sess && g_en_rec_sess) return true;
    if (g_ocr_attempted) return false;
    g_ocr_attempted = true;

    fs::path det_path = find_resource({
        "models/ocr/ch_PP-OCRv5_det_mobile.onnx",
        "backend/.venv/Lib/site-packages/rapidocr/models/ch_PP-OCRv5_det_mobile.onnx",
    });
    fs::path en_rec_path = find_resource({
        "models/ocr/en_PP-OCRv5_rec_mobile.onnx",
        "backend/.venv/Lib/site-packages/rapidocr/models/en_PP-OCRv5_rec_mobile.onnx",
    });
    fs::path en_dict_path = find_resource({"assets/en_dict.txt", "cpp/assets/en_dict.txt"});
    fs::path words_path = find_resource({"assets/en_words.txt", "cpp/assets/en_words.txt"});

    if (det_path.empty() || en_rec_path.empty() || en_dict_path.empty()) {
        std::cerr << "[OCR] Missing PP-OCRv5 models or en_dict.txt\n";
        return false;
    }
    if (!load_ctc_dict(en_dict_path, g_en_dict)) {
        std::cerr << "[OCR] Failed to load en_dict.txt\n";
        return false;
    }
    if (!words_path.empty()) load_word_dict(words_path);

    auto& ort = OrtRuntime::instance();
    if (!ort.init()) return false;
    const int threads = ort_threads(6);

    try {
        g_det_sess = ort.create_session(det_path.string(), threads);
        g_en_rec_sess = ort.create_session(en_rec_path.string(), threads);
        std::cout << "[OCR] Loaded PP-OCRv5 native C++ (det_mobile + en_rec_mobile, lazy ja-sfx server, "
                  << g_word_cost.size() << " words)\n";
        return g_det_sess && g_en_rec_sess;
    } catch (const std::exception& e) {
        std::cerr << "[OCR] Init error: " << e.what() << "\n";
        g_det_sess.reset();
        g_en_rec_sess.reset();
        g_ch_rec_sess.reset();
        return false;
    }
}

bool local_ocr_available() {
    return init_local_ocr();
}

bool japanese_sfx_ocr_available() {
    if (g_ch_rec_sess) return true;
    return !find_resource({
        "models/ocr/ch_PP-OCRv5_rec_server.onnx",
        "backend/.venv/Lib/site-packages/rapidocr/models/ch_PP-OCRv5_rec_server.onnx",
    }).empty();
}

void reset_local_ocr() {
    {
        std::lock_guard<std::mutex> lk(g_ch_mu);
        g_ch_rec_sess.reset();
        g_ch_attempted = false;
    }
    {
        std::lock_guard<std::mutex> lk(g_ocr_mu);
        if (!g_det_sess || !g_en_rec_sess) {
            g_det_sess.reset();
            g_en_rec_sess.reset();
            g_ocr_attempted = false;
        }
    }
}

void run_ocr_page_streaming(const ImageBGR& page_bgr, const std::vector<Panel>& panels,
                            const std::string& direction,
                            const std::function<void(const PanelScript&)>& on_panel) {
    if (panels.empty() || page_bgr.empty()) return;
    ImageGray gray = to_gray(page_bgr);

    // Run whole-page PP-OCRv5 and whole-page WD-ViT scene baseline IN PARALLEL
    auto fut_vis = std::async(std::launch::async, [&]() { return analyze_panel_visuals(page_bgr); });
    auto all_boxes = run_raw_ocr(page_bgr);
    PanelVisualTraits page_traits = fut_vis.get();

    int upper_boxes = 0;
    std::vector<float> heights;
    heights.reserve(all_boxes.size());
    for (const auto& b : all_boxes) {
        if (b.raw_upper && b.text.size() >= 4) ++upper_boxes;
        heights.push_back(b.h());
    }
    bool page_is_upper = all_boxes.empty() ? true : (upper_boxes >= std::max(2, static_cast<int>(0.5 * all_boxes.size())));
    float median_h = 18.0f;
    if (!heights.empty()) {
        std::sort(heights.begin(), heights.end());
        median_h = heights[heights.size() / 2];
    }

    auto raw_clusters = cluster_bubbles(all_boxes, gray);
    auto page_proper_names = extract_page_proper_names(raw_clusters);

    std::unordered_map<int, std::vector<ClusterEntry>> per_panel;
    for (const auto& p : panels) per_panel[p.index] = {};

    for (auto& grp : raw_clusters) {
        float x1 = 1e9f, y1 = 1e9f, x2 = -1e9f, y2 = -1e9f;
        for (const auto& b : grp) {
            x1 = std::min(x1, b.x1);
            y1 = std::min(y1, b.y1);
            x2 = std::max(x2, b.x2);
            y2 = std::max(y2, b.y2);
        }
        DetectedBox bx{x1, y1, x2, y2, 1.0f, "single"};
        float bcx = (x1 + x2) * 0.5f, bcy = (y1 + y2) * 0.5f;

        int best_idx = -1;
        float best_ov = 0.0f;
        for (const auto& p : panels) {
            if (p.bbox_px.size() < 4) continue;
            float iw = std::max(0.0f, std::min(x2, static_cast<float>(p.bbox_px[2])) - std::max(x1, static_cast<float>(p.bbox_px[0])));
            float ih = std::max(0.0f, std::min(y2, static_cast<float>(p.bbox_px[3])) - std::max(y1, static_cast<float>(p.bbox_px[1])));
            float ov = iw * ih;
            if (ov > best_ov) {
                best_ov = ov;
                best_idx = p.index;
            }
        }
        if (best_idx < 0) {
            float best_d = 20.0f;
            for (const auto& p : panels) {
                if (p.bbox_px.size() < 4) continue;
                float dx = std::max({static_cast<float>(p.bbox_px[0]) - bcx, 0.0f, bcx - static_cast<float>(p.bbox_px[2])});
                float dy = std::max({static_cast<float>(p.bbox_px[1]) - bcy, 0.0f, bcy - static_cast<float>(p.bbox_px[3])});
                float d = std::hypot(dx, dy);
                if (d < best_d) {
                    best_d = d;
                    best_idx = p.index;
                }
            }
        }
        if (best_idx >= 0) {
            per_panel[best_idx].push_back({bx, std::move(grp)});
        }
    }

    SpeakerTracker tracker;
    for (const auto& p : panels) {
        auto ps = build_panel_script(per_panel[p.index], page_bgr, gray, p.bbox_px, p.index, direction, page_is_upper,
                                     page_proper_names, median_h, tracker, &page_traits);
        on_panel(ps);
    }
}

std::vector<PanelScript> ocr_page_to_scripts(const ImageBGR& page_bgr, const std::vector<Panel>& panels,
                                             const std::string& direction) {
    std::vector<PanelScript> out;
    out.reserve(panels.size());
    run_ocr_page_streaming(page_bgr, panels, direction, [&](const PanelScript& ps) { out.push_back(ps); });
    return out;
}

PanelScript ocr_panel_to_script(const ImageBGR& crop_bgr, int panel_index, const std::string& direction) {
    ImageGray gray = to_gray(crop_bgr);
    auto boxes = run_raw_ocr(crop_bgr);
    int upper = 0;
    std::vector<float> hs;
    for (const auto& b : boxes) {
        if (b.raw_upper && b.text.size() >= 4) ++upper;
        hs.push_back(b.h());
    }
    bool page_is_upper = boxes.empty() ? true : (upper >= std::max(2, static_cast<int>(0.5 * boxes.size())));
    float median_h = 18.0f;
    if (!hs.empty()) {
        std::sort(hs.begin(), hs.end());
        median_h = hs[hs.size() / 2];
    }
    auto raw_clusters = cluster_bubbles(boxes, gray);
    auto names = extract_page_proper_names(raw_clusters);
    std::vector<ClusterEntry> entries;
    for (auto& g : raw_clusters) {
        float x1 = 1e9f, y1 = 1e9f, x2 = -1e9f, y2 = -1e9f;
        for (const auto& b : g) {
            x1 = std::min(x1, b.x1); y1 = std::min(y1, b.y1);
            x2 = std::max(x2, b.x2); y2 = std::max(y2, b.y2);
        }
        entries.push_back({DetectedBox{x1, y1, x2, y2, 1.0f, "single"}, std::move(g)});
    }
    SpeakerTracker tracker;
    return build_panel_script(entries, crop_bgr, gray, {0, 0, crop_bgr.width, crop_bgr.height}, panel_index, direction,
                              page_is_upper, names, median_h, tracker, nullptr);
}

}  // namespace koma
