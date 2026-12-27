#pragma once

#include <string>
#include <utility>
#include <vector>

#include "models.hpp"

namespace koma {

struct VoiceInfo {
    std::string id;
    std::string gender;
    std::vector<std::string> tags;
};

const std::vector<VoiceInfo>& gemini_voices();
bool is_known_voice(const std::string& voice_id);
std::string voice_gender(const std::string& voice_id);

std::pair<std::string, std::string> infer_profile(const std::string& name, const std::string& archetype);
BrowserVoice browser_prosody(const std::string& name, const std::string& gender, const std::string& age);
std::string normalize_speaker(const std::string& name, const std::string& line_type);

CastMember* find_member(Cast& cast, const std::string& name);
std::pair<CastMember*, bool> ensure_member(Cast& cast, const std::string& name, const std::string& archetype,
                                           int panel_index);

json voices_catalog_json();

}  // namespace koma
