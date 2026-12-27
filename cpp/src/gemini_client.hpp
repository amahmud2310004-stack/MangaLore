#pragma once

#include <string>
#include <vector>

#include "models.hpp"

namespace koma {

/** Optional native WinHTTP Gemini 2.5 Flash VLM + Gemini TTS client (active only when GEMINI_API_KEY is set). */
class GeminiClient {
public:
    GeminiClient(std::string api_key, std::string vlm_model = "gemini-2.5-flash",
                 std::string tts_model = "gemini-2.5-flash-preview-tts", std::string language = "English");

    bool enabled() const { return !api_key_.empty(); }
    const std::string& vlm_model() const { return vlm_model_; }
    const std::string& tts_model() const { return tts_model_; }

    /** Transcribe one cropped manga panel JPEG using Gemini 2.5 Flash structured JSON output. */
    PanelScript generate_panel_script(const std::string& jpeg_path, int panel_index, int total_panels,
                                      const std::string& direction, const std::vector<PanelScript>& previous,
                                      const Cast& cast);

    /** Synthesize one line using Gemini expressive TTS -> cached WAV file. */
    std::string synthesize_tts_to_file(const ScriptLine& line, const CastMember& member,
                                       const std::string& out_dir, const std::string& panel_mood = "");

private:
    std::string post_json(const std::wstring& path_and_query, const std::string& body) const;

    std::string api_key_;
    std::string vlm_model_;
    std::string tts_model_;
    std::string language_;
};

}  // namespace koma
