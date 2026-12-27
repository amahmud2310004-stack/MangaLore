#include "voice_casting.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <set>
#include <unordered_set>

namespace koma {

namespace {

std::string to_lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

uint32_t stable_hash(const std::string& s) {
    // Deterministic FNV-1a 32-bit hash on lowercased string
    uint32_t h = 2166136261u;
    for (unsigned char c : s) {
        h ^= static_cast<uint32_t>(std::tolower(c));
        h *= 16777619u;
    }
    return h;
}

std::unordered_set<std::string> extract_words(const std::string& s) {
    std::unordered_set<std::string> out;
    std::string cur;
    for (unsigned char c : s) {
        if (std::isalpha(c) || c == '-') {
            cur.push_back(static_cast<char>(std::tolower(c)));
        } else if (!cur.empty()) {
            out.insert(cur);
            cur.clear();
        }
    }
    if (!cur.empty()) out.insert(cur);
    return out;
}

bool contains_any_word(const std::unordered_set<std::string>& words, const std::string& full_lower,
                       const std::vector<std::string>& targets) {
    for (const auto& t : targets) {
        if (t.find(' ') != std::string::npos) {
            if (full_lower.find(t) != std::string::npos) return true;
        } else if (words.count(t)) {
            return true;
        }
    }
    return false;
}

}  // namespace

const std::vector<VoiceInfo>& gemini_voices() {
    static const std::vector<VoiceInfo> catalog = {
        // ---- male-leaning
        {"Puck", "male", {"upbeat", "cheerful", "energetic", "playful", "teen", "boy", "young"}},
        {"Fenrir", "male", {"excitable", "energetic", "hot-headed", "loud", "brash", "angry", "rival"}},
        {"Charon", "male", {"informative", "calm", "narrator", "deep", "measured"}},
        {"Orus", "male", {"firm", "serious", "stern", "commanding", "captain", "father"}},
        {"Enceladus", "male", {"breathy", "soft", "shy", "timid", "mysterious", "quiet"}},
        {"Iapetus", "male", {"clear", "earnest", "honest", "student"}},
        {"Umbriel", "male", {"easy-going", "laid-back", "relaxed", "lazy"}},
        {"Algieba", "male", {"smooth", "suave", "cool", "confident", "charming", "handsome"}},
        {"Algenib", "male", {"gravelly", "rough", "gruff", "villain", "tough", "old", "menacing", "brute"}},
        {"Rasalgethi", "male", {"informative", "intellectual", "scholarly", "scientist", "nerdy"}},
        {"Alnilam", "male", {"firm", "strong", "authoritative", "warrior", "soldier", "deep"}},
        {"Schedar", "male", {"even", "calm", "stoic", "cold", "aloof"}},
        {"Achird", "male", {"friendly", "kind", "warm", "gentle"}},
        {"Zubenelgenubi", "male", {"casual", "laid-back", "delinquent", "slacker"}},
        {"Sadachbia", "male", {"lively", "energetic", "cheerful", "kid", "child", "young"}},
        {"Sadaltager", "male", {"knowledgeable", "wise", "mentor", "old", "elderly", "grandfather", "master"}},
        // ---- female-leaning
        {"Zephyr", "female", {"bright", "cheerful", "energetic", "optimistic"}},
        {"Kore", "female", {"firm", "confident", "serious", "determined", "strong", "leader"}},
        {"Leda", "female", {"youthful", "young", "girl", "cute", "child", "kid", "little"}},
        {"Aoede", "female", {"breezy", "carefree", "airy", "dreamy"}},
        {"Callirrhoe", "female", {"easy-going", "relaxed", "casual"}},
        {"Autonoe", "female", {"bright", "optimistic", "teen", "student"}},
        {"Despina", "female", {"smooth", "elegant", "cool", "seductive", "refined", "noble"}},
        {"Erinome", "female", {"clear", "intelligent", "precise", "calm"}},
        {"Laomedeia", "female", {"upbeat", "energetic", "playful", "bubbly", "genki"}},
        {"Achernar", "female", {"soft", "gentle", "shy", "timid", "quiet", "fragile"}},
        {"Gacrux", "female", {"mature", "older", "mother", "wise", "elder", "elderly", "grandmother"}},
        {"Pulcherrima", "female", {"forward", "bold", "brash", "assertive", "tomboy", "fierce"}},
        {"Vindemiatrix", "female", {"gentle", "kind", "calm", "caring"}},
        {"Sulafat", "female", {"warm", "caring", "kind", "motherly"}},
    };
    return catalog;
}

bool is_known_voice(const std::string& voice_id) {
    for (const auto& v : gemini_voices()) {
        if (v.id == voice_id) return true;
    }
    return false;
}

std::string voice_gender(const std::string& voice_id) {
    for (const auto& v : gemini_voices()) {
        if (v.id == voice_id) return v.gender;
    }
    return "neutral";
}

std::pair<std::string, std::string> infer_profile(const std::string& name, const std::string& archetype) {
    static const std::vector<std::string> kMale = {
        "boy", "man", "male", "guy", "he", "him", "father", "dad", "brother", "son",
        "grandpa", "grandfather", "king", "prince", "uncle", "mr", "sir", "lord",
        "old man", "monk", "husband", "gentleman"
    };
    static const std::vector<std::string> kFemale = {
        "girl", "woman", "female", "lady", "she", "her", "mother", "mom", "sister",
        "daughter", "grandma", "grandmother", "queen", "princess", "aunt", "mrs",
        "ms", "miss", "wife", "maid"
    };
    static const std::vector<std::string> kChild = {
        "child", "kid", "little", "toddler", "young child", "boy child", "girl child", "elementary"
    };
    static const std::vector<std::string> kTeen = {
        "teen", "teenage", "teenager", "high school", "student", "youth", "adolescent", "young"
    };
    static const std::vector<std::string> kElder = {
        "old", "elderly", "elder", "aged", "grandpa", "grandma", "grandfather",
        "grandmother", "ancient", "senior"
    };

    std::string full = to_lower(name + " " + archetype);
    auto words = extract_words(full);

    std::string gender = "neutral";
    if (contains_any_word(words, full, kFemale)) gender = "female";
    else if (contains_any_word(words, full, kMale)) gender = "male";

    std::string age = "adult";
    if (contains_any_word(words, full, kChild)) age = "child";
    else if (contains_any_word(words, full, kElder)) age = "elder";
    else if (contains_any_word(words, full, kTeen)) age = "teen";

    return {gender, age};
}

BrowserVoice browser_prosody(const std::string& name, const std::string& gender, const std::string& age) {
    double base_pitch = 0.95;
    if (gender == "female") {
        if (age == "child") base_pitch = 1.45;
        else if (age == "teen") base_pitch = 1.18;
        else if (age == "elder") base_pitch = 0.95;
        else base_pitch = 1.08;
    } else if (gender == "male") {
        if (age == "child") base_pitch = 1.32;
        else if (age == "teen") base_pitch = 0.96;
        else if (age == "elder") base_pitch = 0.74;
        else base_pitch = 0.85;
    } else {
        if (age == "child") base_pitch = 1.35;
        else if (age == "teen") base_pitch = 1.05;
        else if (age == "elder") base_pitch = 0.85;
        else base_pitch = 0.95;
    }

    double base_rate = 1.0;
    if (age == "child") base_rate = 1.10;
    else if (age == "teen") base_rate = 1.05;
    else if (age == "elder") base_rate = 0.88;

    double jitter = (static_cast<int>(stable_hash(name) % 17) - 8) / 100.0;
    double pitch = std::round(std::clamp(base_pitch + jitter, 0.1, 2.0) * 100.0) / 100.0;
    return BrowserVoice{gender, pitch, base_rate};
}

static std::string pick_voice(const std::string& name, const std::string& archetype, const std::string& gender,
                              const std::string& age, const std::unordered_set<std::string>& used) {
    std::string key = to_lower(trim(name));
    if (key == "narrator" && !used.count("Charon")) return "Charon";
    if (key == "sfx" && !used.count("Fenrir")) return "Fenrir";

    auto words = extract_words(archetype + " " + age);
    std::string best = "Kore";
    double best_score = -1e9;
    bool is_reserved_speaker = (key == "narrator" || key == "sfx");

    for (const auto& v : gemini_voices()) {
        double score = 0.0;
        if (gender != "neutral") {
            score += (v.gender == gender) ? 3.0 : -6.0;
        }
        int overlap = 0;
        for (const auto& t : v.tags) {
            if (words.count(t)) ++overlap;
        }
        score += 1.5 * overlap;
        if (used.count(v.id)) score -= 5.0;
        if (!is_reserved_speaker && (v.id == "Charon" || v.id == "Fenrir")) score -= 2.0;
        score += static_cast<double>(stable_hash(name + v.id) % 100) / 1000.0;
        if (score > best_score) {
            best_score = score;
            best = v.id;
        }
    }
    return best;
}

std::string normalize_speaker(const std::string& name, const std::string& line_type) {
    std::string t = trim(name);
    std::string low = to_lower(t);
    if (line_type == "narration" && (t.empty() || low == "narration" || low == "caption" || low == "narrator")) {
        return "Narrator";
    }
    if (line_type == "sfx") return "SFX";
    return t.empty() ? "Unknown" : t;
}

CastMember* find_member(Cast& cast, const std::string& name) {
    auto it = cast.members.find(name);
    if (it != cast.members.end()) return &it->second;
    std::string low = to_lower(name);
    for (auto& [k, m] : cast.members) {
        if (to_lower(k) == low) return &m;
    }
    return nullptr;
}

std::pair<CastMember*, bool> ensure_member(Cast& cast, const std::string& name, const std::string& archetype,
                                           int panel_index) {
    if (auto* existing = find_member(cast, name)) {
        if (existing->archetype.empty() && !archetype.empty()) existing->archetype = archetype;
        return {existing, false};
    }
    auto [gender, age] = infer_profile(name, archetype);
    std::string low = to_lower(name);
    if (low == "narrator" || low == "sfx") {
        gender = "male";
        age = "adult";
    }
    std::unordered_set<std::string> used;
    for (const auto& [_, m] : cast.members) used.insert(m.voice_id);

    CastMember m;
    m.name = name;
    m.archetype = archetype;
    m.gender = gender;
    m.age_group = age;
    m.voice_id = pick_voice(name, archetype, gender, age, used);
    m.browser_voice = browser_prosody(name, gender, age);
    m.first_seen_panel = panel_index;
    m.line_count = 0;

    auto [it, _] = cast.members.emplace(name, std::move(m));
    return {&it->second, true};
}

json voices_catalog_json() {
    json arr = json::array();
    for (const auto& v : gemini_voices()) {
        arr.push_back({{"id", v.id}, {"gender", v.gender}, {"tags", v.tags}});
    }
    return arr;
}

}  // namespace koma
