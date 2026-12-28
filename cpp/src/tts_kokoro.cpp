#include "tts_kokoro.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <memory>
#include <mutex>
#include <sstream>
#include <stdexcept>
#include <thread>
#include <unordered_map>

#include "../third_party/json.hpp"
#include "../third_party/miniz.h"
#include "ort_runtime.hpp"
#include "paths.hpp"
#include "sysinfo.hpp"
#include "voice_casting.hpp"

namespace koma {

namespace {

#ifdef _WIN32
// -------------------- eSpeak-NG dynamic C API (Windows) --------------------
using EspeakInitFn = int(__cdecl*)(int output, int buflength, const char* path, int options);
using EspeakSetVoiceFn = int(__cdecl*)(const char* name);
using EspeakTextToPhonemesFn = const char*(__cdecl*)(const void** textptr, int textmode, int phonememode);

constexpr int kEspeakAudioOutputSynchronous = 2;
constexpr int kEspeakCharsUtf8 = 1;
constexpr int kEspeakPhonemesIpa = 0x02;
#endif

std::mutex g_init_mu;
bool g_init_attempted = false;
bool g_ready = false;

std::unique_ptr<OrtSessionHandle> g_kokoro_sess;
std::unordered_map<std::string, int64_t> g_vocab;  // UTF-8 symbol -> token ID
fs::path g_voices_npz_path;

std::mutex g_voice_cache_mu;
std::unordered_map<std::string, std::vector<float>> g_voice_styles;  // voice_name -> 510 * 256 floats

#ifdef _WIN32
std::mutex g_espeak_mu;
EspeakTextToPhonemesFn g_espeak_phonemes = nullptr;
#else
std::unordered_map<std::string, std::string> g_ipa_lexicon;  // 60k-word eSpeak-NG English IPA lexicon
#endif

std::mutex g_file_locks_mu;
std::unordered_map<std::string, std::shared_ptr<std::mutex>> g_file_locks;

std::shared_ptr<std::mutex> lock_for_key(const std::string& key) {
    std::lock_guard<std::mutex> lk(g_file_locks_mu);
    auto& ptr = g_file_locks[key];
    if (!ptr) ptr = std::make_shared<std::mutex>();
    return ptr;
}

std::string fnv1a_hex64(const std::string& s) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    std::ostringstream oss;
    oss << std::hex << std::setfill('0') << std::setw(16) << h;
    return oss.str();
}

std::string to_lower_ascii(std::string s) {
    for (char& c : s) {
        if (static_cast<unsigned char>(c) < 128) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

bool is_word_char(char c) {
    unsigned char uc = static_cast<unsigned char>(c);
    return std::isalnum(uc) || c == '_';
}

/** Case-insensitive whole-word replacement (handles hyphenated / apostrophe forms cleanly). */
void replace_word_ci(std::string& s, const std::string& target, const std::string& rep) {
    std::string low = to_lower_ascii(s);
    std::string tlow = to_lower_ascii(target);
    size_t pos = 0;
    while ((pos = low.find(tlow, pos)) != std::string::npos) {
        bool left_ok = (pos == 0) || !is_word_char(s[pos - 1]);
        size_t end = pos + tlow.size();
        bool right_ok = (end == s.size()) || !is_word_char(s[end]);
        if (left_ok && right_ok) {
            s.replace(pos, tlow.size(), rep);
            low.replace(pos, tlow.size(), to_lower_ascii(rep));
            pos += rep.size();
        } else {
            pos += 1;
        }
    }
}

void replace_substr(std::string& s, const std::string& from, const std::string& to) {
    if (from.empty()) return;
    size_t pos = 0;
    while ((pos = s.find(from, pos)) != std::string::npos) {
        s.replace(pos, from.size(), to);
        pos += to.size();
    }
}

// -------------------- Kokoro anime-dub voice blending --------------------
const std::unordered_map<std::string, std::vector<std::pair<std::string, float>>>& kokoro_voice_map() {
    static const std::unordered_map<std::string, std::vector<std::pair<std::string, float>>> m = {
        // ---- Expressive Anime Male Dub Voices
        {"Puck", {{"am_puck", 0.85f}, {"am_fenrir", 0.15f}}},
        {"Fenrir", {{"am_fenrir", 0.90f}, {"am_puck", 0.10f}}},
        {"Algieba", {{"am_michael", 0.82f}, {"bm_fable", 0.18f}}},
        {"Iapetus", {{"am_liam", 0.82f}, {"am_puck", 0.18f}}},
        {"Charon", {{"am_adam", 0.78f}, {"bm_george", 0.22f}}},
        {"Orus", {{"am_onyx", 0.78f}, {"am_michael", 0.22f}}},
        {"Alnilam", {{"am_onyx", 0.85f}, {"am_fenrir", 0.15f}}},
        {"Algenib", {{"bm_george", 0.65f}, {"am_onyx", 0.35f}}},
        {"Sadaltager", {{"bm_george", 0.85f}, {"am_adam", 0.15f}}},
        {"Enceladus", {{"am_echo", 0.85f}, {"am_liam", 0.15f}}},
        {"Umbriel", {{"am_eric", 0.85f}, {"am_michael", 0.15f}}},
        {"Rasalgethi", {{"bm_fable", 0.85f}, {"am_michael", 0.15f}}},
        {"Schedar", {{"am_echo", 0.75f}, {"am_onyx", 0.25f}}},
        {"Achird", {{"am_liam", 0.75f}, {"am_michael", 0.25f}}},
        {"Zubenelgenubi", {{"am_eric", 0.70f}, {"am_puck", 0.30f}}},
        {"Sadachbia", {{"am_puck", 0.90f}, {"am_liam", 0.10f}}},
        // ---- Expressive Anime Female Dub Voices
        {"Autonoe", {{"af_heart", 0.78f}, {"af_bella", 0.22f}}},
        {"Zephyr", {{"af_bella", 0.80f}, {"af_sky", 0.20f}}},
        {"Leda", {{"af_sky", 0.76f}, {"af_heart", 0.24f}}},
        {"Kore", {{"af_nova", 0.78f}, {"af_kore", 0.22f}}},
        {"Pulcherrima", {{"af_nova", 0.85f}, {"af_bella", 0.15f}}},
        {"Aoede", {{"af_aoede", 0.80f}, {"af_heart", 0.20f}}},
        {"Despina", {{"bf_emma", 0.75f}, {"af_aoede", 0.25f}}},
        {"Erinome", {{"bf_emma", 0.82f}, {"af_sarah", 0.18f}}},
        {"Laomedeia", {{"af_bella", 0.75f}, {"af_sky", 0.25f}}},
        {"Achernar", {{"af_nicole", 0.65f}, {"af_heart", 0.35f}}},
        {"Gacrux", {{"bf_isabella", 0.75f}, {"af_kore", 0.25f}}},
        {"Callirrhoe", {{"af_sarah", 0.80f}, {"af_heart", 0.20f}}},
        {"Vindemiatrix", {{"af_heart", 0.85f}, {"af_sarah", 0.15f}}},
        {"Sulafat", {{"af_heart", 0.75f}, {"bf_alice", 0.25f}}},
    };
    return m;
}

std::pair<float, std::vector<std::pair<std::string, float>>> kokoro_speed_and_blend(
    const ScriptLine& line, const CastMember& member) {
    std::vector<std::pair<std::string, float>> base;
    auto it = kokoro_voice_map().find(member.voice_id);
    if (it != kokoro_voice_map().end()) {
        base = it->second;
    } else if (member.gender == "female") {
        base = {{"af_heart", 1.0f}};
    } else {
        base = {{"am_puck", 1.0f}};
    }

    float k = static_cast<float>(std::clamp(line.intensity, 0.0, 1.0));
    std::string emo = to_lower_ascii(line.emotion);
    auto has_any = [&](std::initializer_list<const char*> ws) {
        for (const char* w : ws) if (emo.find(w) != std::string::npos) return true;
        return false;
    };

    float speed = 1.04f;
    if (line.type == "narration") {
        speed = 0.98f;
    } else if (line.type == "thought") {
        speed = 0.96f;
    } else if (has_any({"panic", "shock", "terrif", "fear", "alarm"})) {
        speed = 1.08f + 0.10f * k;
    } else if (has_any({"furious", "angry", "rage", "defiant"})) {
        speed = 1.06f + 0.08f * k;
        std::string boost_v = (member.gender == "female") ? "af_nova" : "am_fenrir";
        for (auto& p : base) p.second *= 0.85f;
        base.emplace_back(boost_v, 0.15f);
    } else if (has_any({"excit", "joy", "happy", "cheer"})) {
        speed = 1.06f + 0.06f * k;
    } else if (has_any({"sad", "grief", "cry", "tender", "gentle"})) {
        speed = 0.95f - 0.06f * k;
    } else if (has_any({"tense", "ominous", "menac", "serious"})) {
        speed = 0.96f - 0.04f * k;
    } else if (emo.find("nervous") != std::string::npos) {
        speed = 1.08f + 0.05f * k;
    }

    if (member.age_group == "elder") speed -= 0.06f;
    else if (member.age_group == "child") speed += 0.05f;

    speed = std::round(std::clamp(speed, 0.82f, 1.25f) * 100.0f) / 100.0f;
    return {speed, base};
}

/** Load a single 510x256 float32 voice style matrix from voices-v1.0.bin (.npz archive). */
const std::vector<float>* load_voice_matrix(const std::string& voice_name) {
    {
        std::lock_guard<std::mutex> lk(g_voice_cache_mu);
        auto it = g_voice_styles.find(voice_name);
        if (it != g_voice_styles.end()) return &it->second;
    }

    mz_zip_archive zip{};
    if (!mz_zip_reader_init_file(&zip, g_voices_npz_path.string().c_str(), 0)) {
        return nullptr;
    }
    std::string target = voice_name + ".npy";
    int idx = mz_zip_reader_locate_file(&zip, target.c_str(), nullptr, 0);
    if (idx < 0) {
        mz_zip_reader_end(&zip);
        return nullptr;
    }
    size_t sz = 0;
    void* mem = mz_zip_reader_extract_to_heap(&zip, static_cast<mz_uint>(idx), &sz, 0);
    mz_zip_reader_end(&zip);
    if (!mem || sz < 16) {
        if (mem) mz_free(mem);
        return nullptr;
    }

    const uint8_t* raw = static_cast<const uint8_t*>(mem);
    // Parse NumPy .npy header: \x93NUMPY + major + minor + header_len
    size_t data_offset = 0;
    if (std::memcmp(raw, "\x93NUMPY", 6) == 0) {
        uint8_t major = raw[6];
        if (major == 1) {
            uint16_t hlen = static_cast<uint16_t>(raw[8] | (raw[9] << 8));
            data_offset = 10 + hlen;
        } else {
            uint32_t hlen = static_cast<uint32_t>(raw[8] | (raw[9] << 8) | (raw[10] << 16) | (raw[11] << 24));
            data_offset = 12 + hlen;
        }
    }
    if (data_offset == 0 || data_offset >= sz) {
        mz_free(mem);
        return nullptr;
    }

    size_t n_floats = (sz - data_offset) / sizeof(float);
    std::vector<float> mat(n_floats);
    std::memcpy(mat.data(), raw + data_offset, n_floats * sizeof(float));
    mz_free(mem);

    std::lock_guard<std::mutex> lk(g_voice_cache_mu);
    auto [it, _] = g_voice_styles.emplace(voice_name, std::move(mat));
    return &it->second;
}

#ifdef _WIN32
/** Phonemize one text segment using espeak-ng while preserving Kokoro punctuation cues. */
std::string phonemize_espeak(const std::string& text) {
    if (!g_espeak_phonemes || text.empty()) return "";

    std::lock_guard<std::mutex> lk(g_espeak_mu);
    // Split on punctuation so we keep ! ? , . ; : — … directly in Kokoro's IPA stream
    std::string ipa_out;
    size_t i = 0;
    while (i < text.size()) {
        // Check UTF-8 em-dash (E2 80 94) or ellipsis (E2 80 A6)
        if (i + 2 < text.size() && static_cast<unsigned char>(text[i]) == 0xE2 &&
            static_cast<unsigned char>(text[i + 1]) == 0x80 &&
            (static_cast<unsigned char>(text[i + 2]) == 0x94 || static_cast<unsigned char>(text[i + 2]) == 0xA6)) {
            ipa_out.append(text, i, 3);
            ipa_out.push_back(' ');
            i += 3;
            continue;
        }
        char c = text[i];
        if (c == '.' || c == '!' || c == '?' || c == ',' || c == ';' || c == ':' || c == '"' || c == '(' || c == ')') {
            if (c == '.' && i + 2 < text.size() && text[i + 1] == '.' && text[i + 2] == '.') {
                ipa_out += "… ";
                i += 3;
                continue;
            }
            ipa_out.push_back(c);
            ipa_out.push_back(' ');
            ++i;
            continue;
        }
        size_t start = i;
        while (i < text.size()) {
            char ch = text[i];
            if (ch == '.' || ch == '!' || ch == '?' || ch == ',' || ch == ';' || ch == ':' || ch == '"' ||
                ch == '(' || ch == ')') {
                break;
            }
            if (i + 2 < text.size() && static_cast<unsigned char>(text[i]) == 0xE2 &&
                static_cast<unsigned char>(text[i + 1]) == 0x80 &&
                (static_cast<unsigned char>(text[i + 2]) == 0x94 || static_cast<unsigned char>(text[i + 2]) == 0xA6)) {
                break;
            }
            ++i;
        }
        std::string chunk = text.substr(start, i - start);
        const char* p = chunk.c_str();
        while (p && *p) {
            const void* vp = static_cast<const void*>(p);
            const char* ph = g_espeak_phonemes(&vp, kEspeakCharsUtf8, kEspeakPhonemesIpa);
            p = static_cast<const char*>(vp);
            if (ph && *ph) {
                if (!ipa_out.empty() && ipa_out.back() != ' ') ipa_out.push_back(' ');
                ipa_out += ph;
            }
            if (!vp) break;
        }
    }

    // Map eSpeak IPA tie-bar affricates & flags cleanly into Kokoro's 114-token vocabulary
    replace_substr(ipa_out, "t\xCD\xA1\xCA\x83", "\xCA\xA7");  // t͡ʃ -> ʧ
    replace_substr(ipa_out, "d\xCD\xA1\xCA\x92", "\xCA\xA4");  // d͡ʒ -> ʤ
    replace_substr(ipa_out, "t\xCD\xA1s", "\xCA\xA6");         // t͡s -> ʦ
    replace_substr(ipa_out, "d\xCD\xA1z", "\xCA\xA3");         // d͡z -> ʣ
    replace_substr(ipa_out, "t\xCD\xA1\xC9\x95", "\xCA\xA8");  // t͡ɕ -> ʨ
    replace_substr(ipa_out, "d\xCD\xA1\xCA\x91", "\xCA\xA5");  // d͡ʑ -> ʥ
    replace_substr(ipa_out, "\xCD\xA1", "");                   // strip remaining tie-bars
    replace_substr(ipa_out, "\xEF\xBB\xBF", "");               // strip BOM
    // Trim extra spaces before punctuation
    replace_substr(ipa_out, " ,", ",");
    replace_substr(ipa_out, " .", ".");
    replace_substr(ipa_out, " !", "!");
    replace_substr(ipa_out, " ?", "?");
    replace_substr(ipa_out, " …", "…");
    return ipa_out;
}
#else
// -------------------- Built-in eSpeak-IPA Lexicon + Rule G2P (Android / POSIX) --------------------
bool is_vowel_ch(char c) {
    return c == 'a' || c == 'e' || c == 'i' || c == 'o' || c == 'u' || c == 'y';
}

std::string g2p_fallback_word(const std::string& w) {
    // Clean English orthographic-to-Kokoro-IPA fallback for OOV manga names & neologisms
    if (w.empty()) return "";
    std::string out;
    const size_t n = w.size();
    bool stressed = false;
    auto emit_vowel = [&](const char* v) {
        if (!stressed) { out += "\xCB\x88"; stressed = true; }  // ˈ primary stress on first vowel
        out += v;
    };
    auto starts = [&](size_t pos, const char* lit) -> bool {
        size_t len = std::strlen(lit);
        return pos + len <= n && w.compare(pos, len, lit) == 0;
    };

    for (size_t i = 0; i < n;) {
        if (starts(i, "tion")) { out += "\xCA\x83\xC9\x99n"; i += 4; continue; }   // ʃən
        if (starts(i, "sion")) { out += "\xCA\x92\xC9\x99n"; i += 4; continue; }   // ʒən
        if (starts(i, "igh"))  { emit_vowel("a\xC9\xAA"); i += 3; continue; }      // aɪ
        if (starts(i, "tch"))  { out += "\xCA\xA7"; i += 3; continue; }            // ʧ
        if (starts(i, "dge"))  { out += "\xCA\xA4"; i += 3; continue; }            // ʤ
        if (starts(i, "sh"))   { out += "\xCA\x83"; i += 2; continue; }            // ʃ
        if (starts(i, "ch"))   { out += "\xCA\xA7"; i += 2; continue; }            // ʧ
        if (starts(i, "th"))   { out += "\xCE\xB8"; i += 2; continue; }            // θ
        if (starts(i, "ph"))   { out += "f"; i += 2; continue; }
        if (starts(i, "ng"))   { out += "\xC5\x8B"; i += 2; continue; }            // ŋ
        if (starts(i, "wh"))   { out += "w"; i += 2; continue; }
        if (starts(i, "ck"))   { out += "k"; i += 2; continue; }
        if (starts(i, "qu"))   { out += "kw"; i += 2; continue; }
        if (starts(i, "kn") && i == 0) { out += "n"; i += 2; continue; }
        if (starts(i, "wr") && i == 0) { out += "\xC9\xB9"; i += 2; continue; }
        if (starts(i, "ee") || starts(i, "ea")) { emit_vowel("i\xCB\x90"); i += 2; continue; }
        if (starts(i, "oo"))   { emit_vowel("u\xCB\x90"); i += 2; continue; }
        if (starts(i, "ai") || starts(i, "ay")) { emit_vowel("e\xC9\xAA"); i += 2; continue; }
        if (starts(i, "oa"))   { emit_vowel("o\xCA\x8A"); i += 2; continue; }
        if (starts(i, "ou") || starts(i, "ow")) { emit_vowel("a\xCA\x8A"); i += 2; continue; }
        if (starts(i, "oi") || starts(i, "oy")) { emit_vowel("\xC9\x94\xC9\xAA"); i += 2; continue; }
        if (starts(i, "au") || starts(i, "aw")) { emit_vowel("\xC9\x94\xCB\x90"); i += 2; continue; }
        if (starts(i, "ah"))   { emit_vowel("\xC9\x91\xCB\x90"); i += 2; continue; }
        if (starts(i, "ar"))   { emit_vowel("\xC9\x91\xCB\x90\xC9\xB9"); i += 2; continue; }
        if (starts(i, "er") || starts(i, "ir") || starts(i, "ur")) { emit_vowel("\xC9\x9A"); i += 2; continue; }
        if (starts(i, "or"))   { emit_vowel("\xC9\x94\xCB\x90\xC9\xB9"); i += 2; continue; }

        char c = w[i];
        // Skip doubled consonants (e.g. tt -> t)
        if (i + 1 < n && w[i + 1] == c && !is_vowel_ch(c)) { ++i; continue; }
        // Silent trailing e (when preceded by consonant + earlier vowel)
        if (c == 'e' && i + 1 == n && n >= 3 && stressed && !is_vowel_ch(w[i - 1])) { ++i; continue; }

        bool open_syl = (i + 2 < n && !is_vowel_ch(w[i + 1]) && w[i + 2] == 'e' && i + 3 == n);
        switch (c) {
            case 'a': emit_vowel(open_syl ? "e\xC9\xAA" : (i + 1 == n ? "\xC9\x99" : "\xC3\xA6")); break;
            case 'e': emit_vowel(open_syl ? "i\xCB\x90" : "\xC9\x9B"); break;
            case 'i': emit_vowel(open_syl ? "a\xC9\xAA" : "\xC9\xAA"); break;
            case 'o': emit_vowel(open_syl || i + 1 == n ? "o\xCA\x8A" : "\xC9\x91"); break;
            case 'u': emit_vowel(open_syl ? "ju\xCB\x90" : "\xCA\x8C"); break;
            case 'y':
                if (i == 0) out += "j";
                else emit_vowel(i + 1 == n ? "i" : "\xC9\xAA");
                break;
            case 'c':
                out += (i + 1 < n && (w[i + 1] == 'e' || w[i + 1] == 'i' || w[i + 1] == 'y')) ? "s" : "k";
                break;
            case 'g':
                out += (i + 1 < n && (w[i + 1] == 'e' || w[i + 1] == 'i' || w[i + 1] == 'y')) ? "\xCA\xA4" : "\xC9\xA1";
                break;
            case 'j': out += "\xCA\xA4"; break;
            case 'r': out += "\xC9\xB9"; break;
            case 'x': out += "ks"; break;
            case 'q': out += "k"; break;
            default:
                if (std::isalpha(static_cast<unsigned char>(c))) out.push_back(c);
                break;
        }
        ++i;
    }
    return out;
}

std::string number_to_words_ipa(const std::string& digits);

std::string lookup_word_ipa(const std::string& raw_word) {
    std::string w = to_lower_ascii(raw_word);
    if (w.empty()) return "";
    // Digits -> spoken English words
    bool all_digits = std::all_of(w.begin(), w.end(), [](unsigned char c) { return std::isdigit(c); });
    if (all_digits) return number_to_words_ipa(w);

    auto it = g_ipa_lexicon.find(w);
    if (it != g_ipa_lexicon.end()) return it->second;

    // Possessive 's
    if (w.size() > 2 && w.compare(w.size() - 2, 2, "'s") == 0) {
        std::string stem = w.substr(0, w.size() - 2);
        std::string base = lookup_word_ipa(stem);
        if (!base.empty()) return base + "z";
    }
    // Strip apostrophe and retry
    if (w.find('\'') != std::string::npos) {
        std::string no_ap;
        for (char c : w) if (c != '\'') no_ap.push_back(c);
        auto it2 = g_ipa_lexicon.find(no_ap);
        if (it2 != g_ipa_lexicon.end()) return it2->second;
    }
    // Common inflection suffixes -> stem lookup
    if (w.size() > 4 && w.compare(w.size() - 3, 3, "ing") == 0) {
        std::string s1 = w.substr(0, w.size() - 3);
        if (auto f = g_ipa_lexicon.find(s1); f != g_ipa_lexicon.end()) return f->second + "\xC9\xAA\xC5\x8B";
        if (auto f = g_ipa_lexicon.find(s1 + "e"); f != g_ipa_lexicon.end()) return f->second + "\xC9\xAA\xC5\x8B";
    }
    if (w.size() > 3 && w.compare(w.size() - 2, 2, "ed") == 0) {
        std::string s1 = w.substr(0, w.size() - 2);
        if (auto f = g_ipa_lexicon.find(s1); f != g_ipa_lexicon.end()) return f->second + "d";
        if (auto f = g_ipa_lexicon.find(s1 + "e"); f != g_ipa_lexicon.end()) return f->second + "d";
    }
    if (w.size() > 3 && w.compare(w.size() - 2, 2, "ly") == 0) {
        std::string s1 = w.substr(0, w.size() - 2);
        if (auto f = g_ipa_lexicon.find(s1); f != g_ipa_lexicon.end()) return f->second + "li";
    }
    if (w.size() > 2 && w.back() == 's') {
        std::string s1 = w.substr(0, w.size() - 1);
        if (auto f = g_ipa_lexicon.find(s1); f != g_ipa_lexicon.end()) return f->second + "z";
        if (w.size() > 3 && w.compare(w.size() - 2, 2, "es") == 0) {
            std::string s2 = w.substr(0, w.size() - 2);
            if (auto f = g_ipa_lexicon.find(s2); f != g_ipa_lexicon.end()) return f->second + "\xC9\xAAz";
        }
    }
    return g2p_fallback_word(w);
}

std::string number_to_words_ipa(const std::string& digits) {
    static const char* kOnes[] = {"zero", "one", "two", "three", "four", "five", "six", "seven", "eight", "nine",
                                  "ten", "eleven", "twelve", "thirteen", "fourteen", "fifteen", "sixteen",
                                  "seventeen", "eighteen", "nineteen"};
    static const char* kTens[] = {"", "", "twenty", "thirty", "forty", "fifty", "sixty", "seventy", "eighty", "ninety"};
    std::vector<std::string> words;
    try {
        long long n = std::stoll(digits);
        if (n >= 0 && n < 20) {
            words.push_back(kOnes[n]);
        } else if (n >= 20 && n < 100) {
            words.push_back(kTens[n / 10]);
            if (n % 10) words.push_back(kOnes[n % 10]);
        } else if (n >= 100 && n < 1000) {
            words.push_back(kOnes[n / 100]);
            words.push_back("hundred");
            long long rem = n % 100;
            if (rem >= 20) { words.push_back(kTens[rem / 10]); if (rem % 10) words.push_back(kOnes[rem % 10]); }
            else if (rem > 0) words.push_back(kOnes[rem]);
        } else {
            for (char d : digits) if (d >= '0' && d <= '9') words.push_back(kOnes[d - '0']);
        }
    } catch (...) {
        for (char d : digits) if (d >= '0' && d <= '9') words.push_back(kOnes[d - '0']);
    }
    std::string out;
    for (size_t i = 0; i < words.size(); ++i) {
        if (i) out.push_back(' ');
        auto it = g_ipa_lexicon.find(words[i]);
        out += (it != g_ipa_lexicon.end()) ? it->second : g2p_fallback_word(words[i]);
    }
    return out;
}

std::string phonemize_espeak(const std::string& text) {
    if (text.empty()) return "";
    std::string ipa_out;
    size_t i = 0;
    while (i < text.size()) {
        // UTF-8 em-dash or ellipsis
        if (i + 2 < text.size() && static_cast<unsigned char>(text[i]) == 0xE2 &&
            static_cast<unsigned char>(text[i + 1]) == 0x80 &&
            (static_cast<unsigned char>(text[i + 2]) == 0x94 || static_cast<unsigned char>(text[i + 2]) == 0xA6)) {
            ipa_out.append(text, i, 3);
            ipa_out.push_back(' ');
            i += 3;
            continue;
        }
        // Smart curly apostrophe (E2 80 99) -> handled inside words
        unsigned char uc = static_cast<unsigned char>(text[i]);
        if (std::isalnum(uc)) {
            size_t start = i;
            std::string tok;
            while (i < text.size()) {
                unsigned char c = static_cast<unsigned char>(text[i]);
                if (std::isalnum(c) || c == '\'') {
                    tok.push_back(static_cast<char>(c));
                    ++i;
                } else if (i + 2 < text.size() && c == 0xE2 && static_cast<unsigned char>(text[i + 1]) == 0x80 &&
                           static_cast<unsigned char>(text[i + 2]) == 0x99) {
                    tok.push_back('\'');
                    i += 3;
                } else {
                    break;
                }
            }
            (void)start;
            std::string ph = lookup_word_ipa(tok);
            if (!ph.empty()) {
                if (!ipa_out.empty() && ipa_out.back() != ' ') ipa_out.push_back(' ');
                ipa_out += ph;
            }
            continue;
        }
        char c = text[i];
        if (c == '.' && i + 2 < text.size() && text[i + 1] == '.' && text[i + 2] == '.') {
            ipa_out += "\xE2\x80\xA6 ";
            i += 3;
            continue;
        }
        if (c == '.' || c == '!' || c == '?' || c == ',' || c == ';' || c == ':' || c == '"' || c == '(' || c == ')') {
            ipa_out.push_back(c);
            ipa_out.push_back(' ');
            ++i;
            continue;
        }
        if (c == '-') {
            if (!ipa_out.empty() && ipa_out.back() != ' ') ipa_out.push_back(' ');
            ++i;
            continue;
        }
        ++i;
    }
    replace_substr(ipa_out, " ,", ",");
    replace_substr(ipa_out, " .", ".");
    replace_substr(ipa_out, " !", "!");
    replace_substr(ipa_out, " ?", "?");
    replace_substr(ipa_out, " \xE2\x80\xA6", "\xE2\x80\xA6");
    return ipa_out;
}
#endif

std::vector<int64_t> ipa_to_tokens(const std::string& ipa) {
    std::vector<int64_t> ids;
    size_t i = 0;
    while (i < ipa.size()) {
        unsigned char c0 = static_cast<unsigned char>(ipa[i]);
        size_t len = 1;
        if ((c0 & 0xE0) == 0xC0) len = 2;
        else if ((c0 & 0xF0) == 0xE0) len = 3;
        else if ((c0 & 0xF8) == 0xF0) len = 4;
        if (i + len > ipa.size()) break;
        std::string sym = ipa.substr(i, len);
        i += len;
        auto it = g_vocab.find(sym);
        if (it != g_vocab.end()) {
            ids.push_back(it->second);
        }
    }
    return ids;
}

}  // namespace

std::string prepare_spoken_text(const std::string& text) {
    std::string s = text;
    // Trim
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    s = s.substr(a, b - a);
    if (s.empty()) return s;

    // Em-dash and double-hyphens -> natural breath pause
    replace_substr(s, "\xE2\x80\x94", ", ");
    replace_substr(s, "---", ", ");
    replace_substr(s, "--", ", ");

    // Collapse stacked punctuation
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        if (s[i] == '.' && i + 2 < s.size() && s[i + 1] == '.' && s[i + 2] == '.') {
            while (i < s.size() && s[i] == '.') ++i;
            out += "... ";
        } else if (s[i] == '!' && i + 1 < s.size() && s[i + 1] == '!') {
            while (i < s.size() && s[i] == '!') ++i;
            out.push_back('!');
        } else if (s[i] == '?' && i + 1 < s.size() && s[i + 1] == '?') {
            while (i < s.size() && s[i] == '?') ++i;
            out.push_back('?');
        } else {
            out.push_back(s[i++]);
        }
    }
    // Collapse multiple spaces
    std::string clean;
    bool prev_sp = false;
    for (char c : out) {
        if (std::isspace(static_cast<unsigned char>(c))) {
            if (!prev_sp && !clean.empty()) clean.push_back(' ');
            prev_sp = true;
        } else {
            clean.push_back(c);
            prev_sp = false;
        }
    }
    while (!clean.empty() && clean.back() == ' ') clean.pop_back();

    // Anime/manga phonetic dictionary (same list as backend/services/tts.py)
    static const std::pair<const char*, const char*> kPron[] = {
        {"ki", "kee"},
        {"Asta's", "Ahsta's"},
        {"Asta", "Ahsta"},
        {"Yuno's", "Yoono's"},
        {"Yuno", "Yoono"},
        {"Zetten", "Zet-ten"},
        {"mana", "mahna"},
        {"Grimoire", "grim-wahr"},
        {"Sensei", "sen-say"},
        {"Senpai", "sem-pie"},
        {"Kouhai", "ko-high"},
        {"Jutsu", "joot-soo"},
        {"Shinigami", "shee-nee-gah-mee"},
        {"Bankai", "bahn-kye"},
        {"Hokage", "ho-kah-gay"},
        {"Chakra", "chah-krah"},
        {"Sharingan", "shah-reen-gahn"},
        {"Kamehameha", "kah-may-hah-may-hah"},
        {"Nani", "nah-nee"},
        {"Baka", "bah-kah"},
        {"Sugoi", "soo-goy"},
        {"Kawaii", "kah-wah-ee"},
        {"Onii-chan", "oh-nee-chahn"},
        {"Oniichan", "oh-nee-chahn"},
        {"Onee-chan", "oh-nay-chahn"},
        {"Oneechan", "oh-nay-chahn"},
        {"Noelle", "No-el"},
        {"Yami", "Yah-mee"},
        {"Yuki", "Yoo-kee"},
        {"Tabata", "Tah-bah-tah"},
        {"anti-magic", "anty-magic"},
    };
    for (const auto& [pat, rep] : kPron) {
        replace_word_ci(clean, pat, rep);
    }
    return clean;
}

std::vector<uint8_t> pcm16_to_wav_bytes(const uint8_t* pcm, size_t pcm_bytes, int sample_rate) {
    std::vector<uint8_t> wav(44 + pcm_bytes);
    auto w32 = [&](size_t off, uint32_t v) {
        wav[off + 0] = static_cast<uint8_t>(v & 0xFF);
        wav[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
        wav[off + 2] = static_cast<uint8_t>((v >> 16) & 0xFF);
        wav[off + 3] = static_cast<uint8_t>((v >> 24) & 0xFF);
    };
    auto w16 = [&](size_t off, uint16_t v) {
        wav[off + 0] = static_cast<uint8_t>(v & 0xFF);
        wav[off + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    };

    std::memcpy(wav.data(), "RIFF", 4);
    w32(4, static_cast<uint32_t>(36 + pcm_bytes));
    std::memcpy(wav.data() + 8, "WAVEfmt ", 8);
    w32(16, 16);                                     // PCM chunk size
    w16(20, 1);                                      // PCM format
    w16(22, 1);                                      // mono
    w32(24, static_cast<uint32_t>(sample_rate));     // sample rate
    w32(28, static_cast<uint32_t>(sample_rate * 2)); // byte rate
    w16(32, 2);                                      // block align
    w16(34, 16);                                     // bits per sample
    std::memcpy(wav.data() + 36, "data", 4);
    w32(40, static_cast<uint32_t>(pcm_bytes));
    if (pcm_bytes > 0) std::memcpy(wav.data() + 44, pcm, pcm_bytes);
    return wav;
}

std::vector<uint8_t> float32_to_wav_bytes(const std::vector<float>& samples, int sample_rate) {
    float peak = 0.0f;
    for (float x : samples) peak = std::max(peak, std::abs(x));
    float gain = (peak > 1e-4f) ? (0.84f / peak) : 1.0f;

    std::vector<int16_t> pcm(samples.size());
    for (size_t i = 0; i < samples.size(); ++i) {
        float v = std::clamp(samples[i] * gain * 32767.0f, -32768.0f, 32767.0f);
        pcm[i] = static_cast<int16_t>(std::lrint(v));
    }
    return pcm16_to_wav_bytes(reinterpret_cast<const uint8_t*>(pcm.data()), pcm.size() * sizeof(int16_t), sample_rate);
}

KokoroTTS& KokoroTTS::instance() {
    static KokoroTTS inst;
    return inst;
}

bool KokoroTTS::init() {
    std::lock_guard<std::mutex> lk(g_init_mu);
    if (g_ready) return true;
    if (g_init_attempted) return false;
    g_init_attempted = true;

    fs::path model_path = find_resource({
        "models/kokoro/kokoro-v1.0.int8.onnx",
        "backend/models/kokoro/kokoro-v1.0.int8.onnx",
    });
    fs::path voices_path = find_resource({
        "models/kokoro/voices-v1.0.bin",
        "backend/models/kokoro/voices-v1.0.bin",
    });
    fs::path vocab_path = find_resource({
        "assets/kokoro_vocab.json",
        "cpp/assets/kokoro_vocab.json",
    });

#ifdef _WIN32
    fs::path espeak_dll = find_resource({
        "espeak-ng.dll",
        "bin/espeak-ng.dll",
        "backend/.venv/Lib/site-packages/espeakng_loader/espeak-ng.dll",
    });
    fs::path espeak_data = find_resource({
        "espeak-ng-data",
        "bin/espeak-ng-data",
        "backend/.venv/Lib/site-packages/espeakng_loader/espeak-ng-data",
    });

    if (model_path.empty() || voices_path.empty() || vocab_path.empty() || espeak_dll.empty() || espeak_data.empty()) {
        std::cerr << "[Kokoro] Missing Kokoro model, voices, vocab, or espeak-ng runtime\n";
        return false;
    }
#else
    if (model_path.empty() || voices_path.empty() || vocab_path.empty()) {
        std::cerr << "[Kokoro] Kokoro model or voices pack not installed yet (download via Model Manager)\n";
        return false;
    }
#endif

    // Load kokoro_vocab.json
    try {
        std::ifstream vf(vocab_path);
        json vj = json::parse(vf);
        g_vocab.clear();
        for (auto it = vj.begin(); it != vj.end(); ++it) {
            g_vocab[it.key()] = it.value().get<int64_t>();
        }
    } catch (const std::exception& e) {
        std::cerr << "[Kokoro] Failed to parse kokoro_vocab.json: " << e.what() << "\n";
        return false;
    }

#ifdef _WIN32
    // Load espeak-ng.dll dynamically
    HMODULE emod = LoadLibraryW(espeak_dll.c_str());
    if (!emod) {
        std::cerr << "[Kokoro] Failed to load espeak-ng.dll\n";
        return false;
    }
    auto e_init = reinterpret_cast<EspeakInitFn>(GetProcAddress(emod, "espeak_Initialize"));
    auto e_voice = reinterpret_cast<EspeakSetVoiceFn>(GetProcAddress(emod, "espeak_SetVoiceByName"));
    g_espeak_phonemes = reinterpret_cast<EspeakTextToPhonemesFn>(GetProcAddress(emod, "espeak_TextToPhonemes"));
    if (!e_init || !e_voice || !g_espeak_phonemes) {
        std::cerr << "[Kokoro] Required espeak-ng exports not found\n";
        return false;
    }
    // espeak_Initialize expects the directory containing "espeak-ng-data"
    std::string data_parent = espeak_data.parent_path().string();
    int sr = e_init(kEspeakAudioOutputSynchronous, 0, data_parent.c_str(), 0);
    if (sr <= 0) {
        std::cerr << "[Kokoro] espeak_Initialize failed (path=" << data_parent << ")\n";
        return false;
    }
    e_voice("en-us");
#else
    // Load bundled 60k-word eSpeak-NG English IPA lexicon (zero native espeak-ng dependency)
    if (g_ipa_lexicon.empty()) {
        fs::path lex_path = find_resource({"assets/en_ipa_lexicon.tsv", "cpp/assets/en_ipa_lexicon.tsv"});
        if (!lex_path.empty()) {
            std::ifstream lf(lex_path);
            std::string line;
            g_ipa_lexicon.reserve(65000);
            while (std::getline(lf, line)) {
                size_t tab = line.find('\t');
                if (tab != std::string::npos && tab > 0 && tab + 1 < line.size()) {
                    std::string val = line.substr(tab + 1);
                    if (!val.empty() && val.back() == '\r') val.pop_back();
                    g_ipa_lexicon.emplace(line.substr(0, tab), std::move(val));
                }
            }
        }
    }
#endif

    // Load Kokoro ONNX model
    auto& ort = OrtRuntime::instance();
    if (!ort.init()) return false;
    const int threads = ort_threads(4);

    try {
        g_kokoro_sess = ort.create_session(model_path.string(), threads, /*light_opt=*/false, /*enable_arena=*/true);
        if (!g_kokoro_sess) return false;
        g_voices_npz_path = voices_path;
        g_ready = true;
        std::cout << "[Kokoro] Loaded Kokoro-82M INT8 native C++ (" << g_vocab.size() << " IPA tokens)\n";
        return true;
    } catch (const std::exception& e) {
        std::cerr << "[Kokoro] ONNX init error: " << e.what() << "\n";
        return false;
    }
}

void KokoroTTS::reload() {
    std::lock_guard<std::mutex> lk(g_init_mu);
    g_kokoro_sess.reset();
    {
        std::lock_guard<std::mutex> vlk(g_voice_cache_mu);
        g_voice_styles.clear();
    }
    g_ready = false;
    g_init_attempted = false;
}

bool KokoroTTS::available() {
    return init();
}

std::vector<float> KokoroTTS::synthesize_samples(const std::string& spoken_text,
                                                 const std::vector<std::pair<std::string, float>>& blend,
                                                 float speed) {
    if (!available()) throw std::runtime_error("Kokoro TTS unavailable");
    std::string ipa = phonemize_espeak(spoken_text);
    auto all_ids = ipa_to_tokens(ipa);
    if (all_ids.empty()) return std::vector<float>(2400, 0.0f);  // 100ms silence fallback

    // Resolve voice matrices once
    std::vector<std::pair<const std::vector<float>*, float>> mats;
    float wsum = 0.0f;
    for (const auto& [vname, w] : blend) {
        if (const auto* m = load_voice_matrix(vname)) {
            mats.emplace_back(m, w);
            wsum += w;
        }
    }
    if (mats.empty()) {
        if (const auto* fb = load_voice_matrix("am_puck")) {
            mats.emplace_back(fb, 1.0f);
            wsum = 1.0f;
        } else {
            throw std::runtime_error("No Kokoro voice embeddings found in voices-v1.0.bin");
        }
    }

    auto& ort = OrtRuntime::instance();
    std::vector<float> full_audio;

    // Chunk to <= 460 tokens per forward pass (Kokoro hard max is 510 phonemes + 2 pads)
    constexpr size_t kMaxChunk = 460;
    size_t pos = 0;
    while (pos < all_ids.size()) {
        size_t end = std::min(all_ids.size(), pos + kMaxChunk);
        if (end < all_ids.size()) {
            // Try breaking cleanly on a space (token 16) or punctuation (1..6)
            for (size_t k = end; k > pos + kMaxChunk / 2; --k) {
                int64_t tid = all_ids[k - 1];
                if (tid == 16 || (tid >= 1 && tid <= 6)) {
                    end = k;
                    break;
                }
            }
        }
        size_t n_ph = end - pos;
        std::vector<int64_t> tokens;
        tokens.reserve(n_ph + 2);
        tokens.push_back(0);
        tokens.insert(tokens.end(), all_ids.begin() + static_cast<ptrdiff_t>(pos),
                      all_ids.begin() + static_cast<ptrdiff_t>(end));
        tokens.push_back(0);
        pos = end;

        // Pick blended 256-dim style vector at row index = min(509, n_ph)
        size_t row_idx = std::min<size_t>(509, n_ph);
        std::vector<float> style(256, 0.0f);
        for (const auto& [mat, w] : mats) {
            size_t rows = mat->size() / 256;
            size_t r = std::min(row_idx, rows > 0 ? rows - 1 : 0);
            const float* src = mat->data() + r * 256;
            float norm_w = (wsum > 0.0f) ? (w / wsum) : w;
            for (size_t d = 0; d < 256; ++d) style[d] += src[d] * norm_w;
        }
        float spd = std::clamp(speed, 0.75f, 1.40f);

        OrtValue* t_tok = nullptr;
        OrtValue* t_sty = nullptr;
        OrtValue* t_spd = nullptr;
        OrtValue* out_t = nullptr;
        try {
            t_tok = ort.make_i64_tensor(tokens.data(), tokens.size(), {1, static_cast<int64_t>(tokens.size())});
            t_sty = ort.make_f32_tensor(style.data(), style.size(), {1, 256});
            t_spd = ort.make_f32_tensor(&spd, 1, {1});

            const char* in_names[3] = {
                g_kokoro_sess->input_names[0].c_str(),
                g_kokoro_sess->input_names[1].c_str(),
                g_kokoro_sess->input_names[2].c_str(),
            };
            OrtValue* in_vals[3] = {t_tok, t_sty, t_spd};
            const char* out_names[1] = {g_kokoro_sess->output_names[0].c_str()};

            ort.check(ort.api()->Run(g_kokoro_sess->session, nullptr, in_names, in_vals, 3, out_names, 1, &out_t),
                      "KokoroRun");

            auto shape = ort.tensor_shape(out_t);
            size_t n_samp = 1;
            for (auto d : shape) n_samp *= static_cast<size_t>(std::max<int64_t>(1, d));
            float* ptr = nullptr;
            ort.check(ort.api()->GetTensorMutableData(out_t, reinterpret_cast<void**>(&ptr)), "KokoroOutData");
            full_audio.insert(full_audio.end(), ptr, ptr + n_samp);
        } catch (...) {
            if (t_tok) ort.api()->ReleaseValue(t_tok);
            if (t_sty) ort.api()->ReleaseValue(t_sty);
            if (t_spd) ort.api()->ReleaseValue(t_spd);
            if (out_t) ort.api()->ReleaseValue(out_t);
            throw;
        }
        if (t_tok) ort.api()->ReleaseValue(t_tok);
        if (t_sty) ort.api()->ReleaseValue(t_sty);
        if (t_spd) ort.api()->ReleaseValue(t_spd);
        if (out_t) ort.api()->ReleaseValue(out_t);
    }

    return full_audio;
}

std::string KokoroTTS::synthesize_to_file(const ScriptLine& line, const CastMember& member,
                                          const std::string& out_dir, const std::string& /*panel_mood*/) {
    std::error_code ec;
    fs::create_directories(out_dir, ec);

    auto [speed, blend] = kokoro_speed_and_blend(line, member);
    std::string spoken = prepare_spoken_text(line.text);

    std::ostringstream key_ss;
    key_ss << "kokoro_cpp_v1|";
    for (const auto& [vn, w] : blend) key_ss << vn << ":" << std::fixed << std::setprecision(2) << w << ",";
    key_ss << "|" << speed << "|" << spoken;
    std::string key = fnv1a_hex64(key_ss.str());

    fs::path out_path = fs::path(out_dir) / (key + ".wav");
    if (fs::exists(out_path, ec)) return out_path.string();

    auto mu = lock_for_key(key);
    std::lock_guard<std::mutex> lk(*mu);
    if (fs::exists(out_path, ec)) return out_path.string();

    auto samples = synthesize_samples(spoken, blend, speed);
    auto wav = float32_to_wav_bytes(samples, 24000);

    fs::path tmp_path = out_path;
    tmp_path += ".tmp";
    {
        std::ofstream f(tmp_path, std::ios::binary);
        f.write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
    }
    fs::rename(tmp_path, out_path, ec);
    if (ec) {
        fs::remove(out_path, ec);
        fs::rename(tmp_path, out_path, ec);
    }
    return out_path.string();
}

std::string KokoroTTS::preview_voice_to_file(const std::string& voice_id, const std::string& out_dir) {
    std::string g = voice_gender(voice_id);
    CastMember dummy;
    dummy.name = voice_id;
    dummy.archetype = g + " anime character";
    dummy.gender = g;
    dummy.age_group = "teen";
    dummy.voice_id = voice_id;

    ScriptLine line;
    line.speaker = voice_id;
    line.speaker_archetype = dummy.archetype;
    line.type = "dialogue";
    line.text = "Wait! Don't give up yet—we're pushing past our limits right here!";
    line.emotion = "excited";
    line.intensity = 0.75;
    line.delivery = "energetic anime dub delivery";
    return synthesize_to_file(line, dummy, out_dir, "energetic");
}

}  // namespace koma
