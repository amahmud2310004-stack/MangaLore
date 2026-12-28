#include "gemini_client.hpp"

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#endif

#include "paths.hpp"
#include "platform_hooks.hpp"
#include "tts_kokoro.hpp"

namespace koma {

namespace {

static const char kB64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

std::string base64_encode(const uint8_t* data, size_t len) {
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = static_cast<uint32_t>(data[i]) << 16;
        if (i + 1 < len) v |= static_cast<uint32_t>(data[i + 1]) << 8;
        if (i + 2 < len) v |= static_cast<uint32_t>(data[i + 2]);
        out.push_back(kB64[(v >> 18) & 63]);
        out.push_back(kB64[(v >> 12) & 63]);
        out.push_back((i + 1 < len) ? kB64[(v >> 6) & 63] : '=');
        out.push_back((i + 2 < len) ? kB64[v & 63] : '=');
    }
    return out;
}

std::vector<uint8_t> base64_decode(const std::string& in) {
    static int tbl[256];
    static bool init = false;
    if (!init) {
        std::fill(std::begin(tbl), std::end(tbl), -1);
        for (int i = 0; i < 64; ++i) tbl[static_cast<unsigned char>(kB64[i])] = i;
        init = true;
    }
    std::vector<uint8_t> out;
    out.reserve((in.size() * 3) / 4);
    int val = 0, valb = -8;
    for (unsigned char c : in) {
        int d = tbl[c];
        if (d == -1) continue;
        val = (val << 6) + d;
        valb += 6;
        if (valb >= 0) {
            out.push_back(static_cast<uint8_t>((val >> valb) & 0xFF));
            valb -= 8;
        }
    }
    return out;
}

std::string fnv1a_hex(const std::string& s) {
    uint64_t h = 14695981039346656037ULL;
    for (unsigned char c : s) {
        h ^= c;
        h *= 1099511628211ULL;
    }
    std::ostringstream oss;
    oss << std::hex << std::setfill('0') << std::setw(16) << h;
    return oss.str();
}

std::string intensity_word(double x) {
    if (x >= 0.85) return "extremely";
    if (x >= 0.65) return "very";
    if (x >= 0.40) return "noticeably";
    if (x >= 0.20) return "slightly";
    return "subtly";
}

std::string format_context(const std::vector<PanelScript>& prev) {
    if (prev.empty()) return "(this is the first panel of the page)";
    size_t start = prev.size() > 3 ? prev.size() - 3 : 0;
    std::ostringstream oss;
    for (size_t i = start; i < prev.size(); ++i) {
        const auto& ps = prev[i];
        oss << "Panel " << ps.panel_index << " [mood: " << ps.panel_mood << "]\n";
        if (ps.lines.empty()) oss << "  (no text)\n";
        for (const auto& ln : ps.lines) {
            oss << "  " << ln.speaker << " (" << ln.type << ", " << ln.emotion << "): \"" << ln.text << "\"\n";
        }
    }
    return oss.str();
}

std::string format_cast(const Cast& cast) {
    std::ostringstream oss;
    int count = 0;
    for (const auto& [_, m] : cast.members) {
        if (m.name == "Narrator" || m.name == "SFX") continue;
        oss << "- " << m.name << ": " << (m.archetype.empty() ? "unknown traits" : m.archetype) << "\n";
        ++count;
    }
    return count > 0 ? oss.str() : "(no characters identified yet)";
}

}  // namespace

GeminiClient::GeminiClient(std::string api_key, std::string vlm_model, std::string tts_model, std::string language)
    : api_key_(std::move(api_key)),
      vlm_model_(std::move(vlm_model)),
      tts_model_(std::move(tts_model)),
      language_(std::move(language)) {}

bool GeminiClient::enabled() const {
    std::lock_guard<std::mutex> lk(cfg_mu_);
    return !api_key_.empty();
}
std::string GeminiClient::vlm_model() const {
    std::lock_guard<std::mutex> lk(cfg_mu_);
    return vlm_model_;
}
std::string GeminiClient::tts_model() const {
    std::lock_guard<std::mutex> lk(cfg_mu_);
    return tts_model_;
}
std::string GeminiClient::language() const {
    std::lock_guard<std::mutex> lk(cfg_mu_);
    return language_;
}
void GeminiClient::reconfigure(std::string api_key, std::string vlm_model, std::string tts_model, std::string language) {
    std::lock_guard<std::mutex> lk(cfg_mu_);
    api_key_ = std::move(api_key);
    if (!vlm_model.empty()) vlm_model_ = std::move(vlm_model);
    if (!tts_model.empty()) tts_model_ = std::move(tts_model);
    if (!language.empty()) language_ = std::move(language);
}

std::string GeminiClient::post_json(const std::string& path_and_query, const std::string& body) const {
#ifdef _WIN32
    std::wstring wpath = utf8_to_wide(path_and_query);
    HINTERNET hSession = WinHttpOpen(L"KomaVoiceCpp/1.0", WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) throw std::runtime_error("WinHttpOpen failed");
    struct Guard {
        HINTERNET s = nullptr, c = nullptr, r = nullptr;
        ~Guard() {
            if (r) WinHttpCloseHandle(r);
            if (c) WinHttpCloseHandle(c);
            if (s) WinHttpCloseHandle(s);
        }
    } g{hSession};

    WinHttpSetTimeouts(hSession, 10000, 15000, 60000, 60000);
    g.c = WinHttpConnect(hSession, L"generativelanguage.googleapis.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!g.c) throw std::runtime_error("WinHttpConnect failed");

    g.r = WinHttpOpenRequest(g.c, L"POST", wpath.c_str(), nullptr, WINHTTP_NO_REFERER,
                             WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (!g.r) throw std::runtime_error("WinHttpOpenRequest failed");

    const wchar_t* hdrs = L"Content-Type: application/json\r\n";
    BOOL ok = WinHttpSendRequest(g.r, hdrs, static_cast<DWORD>(-1),
                                 const_cast<char*>(body.data()), static_cast<DWORD>(body.size()),
                                 static_cast<DWORD>(body.size()), 0);
    if (!ok || !WinHttpReceiveResponse(g.r, nullptr)) {
        throw std::runtime_error("WinHttpSendRequest/ReceiveResponse failed");
    }

    DWORD status = 0, status_sz = sizeof(status);
    WinHttpQueryHeaders(g.r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                        &status, &status_sz, WINHTTP_NO_HEADER_INDEX);

    std::string resp;
    DWORD avail = 0;
    while (WinHttpQueryDataAvailable(g.r, &avail) && avail > 0) {
        std::string chunk(avail, '\0');
        DWORD read = 0;
        if (!WinHttpReadData(g.r, chunk.data(), avail, &read)) break;
        chunk.resize(read);
        resp += chunk;
    }
    if (status < 200 || status >= 300) {
        throw std::runtime_error("Gemini HTTP " + std::to_string(status) + ": " + resp.substr(0, 240));
    }
    return resp;
#else
    if (!platform_hooks().http_post_json) {
        throw std::runtime_error("HTTP POST bridge not available");
    }
    int status = 0;
    std::string url = "https://generativelanguage.googleapis.com" + path_and_query;
    std::string resp = platform_hooks().http_post_json(url, body, &status);
    if (status < 200 || status >= 300) {
        throw std::runtime_error("Gemini HTTP " + std::to_string(status) + ": " + resp.substr(0, 240));
    }
    return resp;
#endif
}

PanelScript GeminiClient::generate_panel_script(const std::string& jpeg_path, int panel_index, int total_panels,
                                                const std::string& direction, const std::vector<PanelScript>& previous,
                                                const Cast& cast) {
    std::string key, vmodel, lang;
    {
        std::lock_guard<std::mutex> lk(cfg_mu_);
        key = api_key_;
        vmodel = vlm_model_;
        lang = language_;
    }
    if (key.empty()) throw std::runtime_error("GEMINI_API_KEY not configured");
    std::ifstream f(jpeg_path, std::ios::binary);
    if (!f) throw std::runtime_error("Panel image missing: " + jpeg_path);
    std::vector<uint8_t> bytes((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());

    std::string order_hint = (direction == "rtl")
                                 ? "Japanese manga order: right-to-left, top-to-bottom"
                                 : "Western comic order: left-to-right, top-to-bottom";

    std::ostringstream sys;
    sys << "You are a manga script supervisor preparing an expressive audio-drama script. "
        << "Transcribe every meaningful spoken line in reading order (" << order_hint << ") in " << lang << ". "
        << "Skip publisher credits and put Japanese/written SFX into sfx_events (never into lines). "
        << "If a panel only has ONE speaker across multiple bubbles, assign the EXACT SAME speaker to each. "
        << "Always include visual gender and age in speaker_archetype. "
        << "Return strict JSON matching {panel_index, panel_mood, panel_ambience, sfx_events, lines}.";

    std::ostringstream user;
    user << "Panel " << (panel_index + 1) << " of " << total_panels << " (panel_index = " << panel_index << ").\n\n"
         << "ACTIVE CAST:\n" << format_cast(cast) << "\n"
         << "STORY SO FAR:\n" << format_context(previous) << "\n"
         << "Return the JSON script for THIS panel only.";

    json payload = {
        {"systemInstruction", {{"parts", {{{"text", sys.str()}}}}}},
        {"contents", {{{"parts", {
            {{"inlineData", {{"mimeType", "image/jpeg"}, {"data", base64_encode(bytes.data(), bytes.size())}}}},
            {{"text", user.str()}}
        }}}}},
        {"generationConfig", {
            {"responseMimeType", "application/json"},
            {"temperature", 0.4}
        }}
    };

    std::string path = "/v1beta/models/" + vmodel + ":generateContent?key=" + key;
    std::string raw_resp = post_json(path, payload.dump());
    json rj = json::parse(raw_resp);
    std::string txt = rj["candidates"][0]["content"]["parts"][0]["text"].get<std::string>();
    json pj = json::parse(txt);
    PanelScript ps = pj.get<PanelScript>();
    ps.panel_index = panel_index;
    return ps;
}

std::string GeminiClient::synthesize_tts_to_file(const ScriptLine& line, const CastMember& member,
                                                 const std::string& out_dir, const std::string& panel_mood) {
    std::string key, tmodel;
    {
        std::lock_guard<std::mutex> lk(cfg_mu_);
        key = api_key_;
        tmodel = tts_model_;
    }
    if (key.empty()) throw std::runtime_error("GEMINI_API_KEY not configured");
    std::error_code ec;
    fs::create_directories(out_dir, ec);

    std::string who = !member.archetype.empty() ? member.archetype
                                                : (!line.speaker_archetype.empty() ? line.speaker_archetype : "an anime character");
    std::ostringstream pr;
    if (line.type == "narration") {
        pr << "Narrate like an expressive anime narrator setting a "
           << (panel_mood.empty() ? "dramatic" : panel_mood) << " scene";
    } else if (line.type == "thought") {
        pr << "Voice the inner thoughts of " << who << " like an English anime dub actor, intimate and close to the mic";
    } else {
        pr << "Perform like a professional English anime dub voice actor playing " << who;
    }
    pr << ", sounding " << intensity_word(line.intensity) << " " << line.emotion;
    if (!line.delivery.empty()) pr << ", delivery: " << line.delivery;
    pr << ". Say only the quoted line:\n\"" << prepare_spoken_text(line.text) << "\"";

    std::string fkey = fnv1a_hex("gemini|" + member.voice_id + "|" + pr.str());
    fs::path out_path = fs::path(out_dir) / (fkey + ".wav");
    if (fs::exists(out_path, ec)) return out_path.string();

    json payload = {
        {"contents", {{{"parts", {{{"text", pr.str()}}}}}}},
        {"generationConfig", {
            {"responseModalities", {"AUDIO"}},
            {"speechConfig", {
                {"voiceConfig", {
                    {"prebuiltVoiceConfig", {{"voiceName", member.voice_id}}}
                }}
            }}
        }}
    };

    std::string path = "/v1beta/models/" + tmodel + ":generateContent?key=" + key;
    std::string raw_resp = post_json(path, payload.dump());
    json rj = json::parse(raw_resp);

    std::string b64_audio, mime;
    for (const auto& cand : rj.value("candidates", json::array())) {
        for (const auto& part : cand["content"].value("parts", json::array())) {
            if (part.contains("inlineData") && part["inlineData"].contains("data")) {
                b64_audio = part["inlineData"]["data"].get<std::string>();
                mime = part["inlineData"].value("mimeType", std::string{});
                break;
            }
        }
        if (!b64_audio.empty()) break;
    }
    if (b64_audio.empty()) throw std::runtime_error("Gemini TTS returned no audio");

    auto raw = base64_decode(b64_audio);
    std::vector<uint8_t> wav;
    if (raw.size() >= 4 && raw[0] == 'R' && raw[1] == 'I' && raw[2] == 'F' && raw[3] == 'F') {
        wav = std::move(raw);
    } else {
        int rate = 24000;
        size_t rp = mime.find("rate=");
        if (rp != std::string::npos) {
            try { rate = std::stoi(mime.substr(rp + 5)); } catch (...) {}
        }
        wav = pcm16_to_wav_bytes(raw.data(), raw.size(), rate);
    }

    fs::path tmp = out_path;
    tmp += ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary);
        f.write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
    }
    fs::rename(tmp, out_path, ec);
    return out_path.string();
}

}  // namespace koma
