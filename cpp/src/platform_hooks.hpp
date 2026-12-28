#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace koma {

/** Optional platform callbacks registered by Android JNI (or other non-Windows hosts). */
struct PlatformHooks {
    // HTTPS GET & POST JSON (on Android, routed through HttpURLConnection for native TLS trust store & proxy)
    std::function<std::vector<uint8_t>(const std::string& url, const std::string& referer, int* out_status)> http_get;
    std::function<std::string(const std::string& url, const std::string& json_body, int* out_status)> http_post_json;

    // Native PDF renderer (on Android, routed through android.graphics.pdf.PdfRenderer)
    std::function<int(const std::string& pdf_path)> pdf_page_count;
    std::function<std::vector<uint8_t>(const std::string& pdf_path, int page_index, int* out_w, int* out_h)> pdf_render_bgr;

    // Native offline TextToSpeech fallback -> cached WAV file (on Android, android.speech.tts.TextToSpeech)
    std::function<bool(const std::string& text, const std::string& gender, const std::string& age_group,
                       const std::string& emotion, double intensity, const std::string& out_wav_path)>
        android_tts_to_wav;

    // In-App AI Model Manager callbacks (Android)
    std::function<std::string()> get_models_status_json;
    std::function<bool(const std::string& pack_id)> start_model_download;
    std::function<bool(const std::string& pack_id)> cancel_model_download;
    std::function<bool(const std::string& pack_id)> delete_model_pack;
};

inline PlatformHooks& platform_hooks() {
    static PlatformHooks hooks;
    return hooks;
}

}  // namespace koma
