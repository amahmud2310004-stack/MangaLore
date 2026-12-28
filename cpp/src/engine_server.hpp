#pragma once

#include <atomic>
#include <filesystem>
#include <memory>
#include <string>

namespace koma {

namespace fs = std::filesystem;

struct EngineConfig {
    std::string host = "127.0.0.1";
    int port = 0;  // 0 = bind ephemeral loopback port
    bool require_token = true;
    bool is_mobile = false;

    std::string gemini_api_key;
    std::string gemini_model = "gemini-2.5-flash";
    std::string gemini_tts_model = "gemini-2.5-flash-preview-tts";
    std::string vlm_mode = "auto";  // auto | gemini | ocr
    std::string tts_mode = "auto";  // auto | gemini | kokoro | android | browser
    std::string script_language = "English";

    size_t max_upload_mb = 25;
    size_t max_book_upload_mb = 250;

    fs::path data_root;
    fs::path data_dir;
    fs::path ui_dir;
    fs::path ui_html_path;
};

/** Cross-platform embedded MangaLore C++20 engine (HTTP/SSE/WAV loopback bridge + PreparseManager + AI stack). */
class EngineServer {
public:
    EngineServer();
    ~EngineServer();

    EngineServer(const EngineServer&) = delete;
    EngineServer& operator=(const EngineServer&) = delete;

    /** Start the engine asynchronously (binds loopback port and spawns server thread). */
    bool start(const EngineConfig& cfg);

    /** Block until server stops (used by headless CLI mode). */
    void wait();

    /** Stop the server and background pre-parser cleanly. */
    void stop();

    /** Hot-reload OCR, Vision, and Kokoro models after downloading/importing new packs. */
    void reload_models();

    bool running() const;
    int bound_port() const;
    std::string session_token() const;
    std::string base_url() const;
    std::string launch_url() const;
    bool models_warm() const;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

/** Helper to load .env defaults from a directory list. */
EngineConfig build_default_engine_config(const fs::path& data_root, bool require_token, bool is_mobile);

}  // namespace koma
