#pragma once

#include <string>
#include <vector>

#include "models.hpp"

namespace koma {

/** Normalize punctuation and apply anime/manga pronunciation hints for spoken TTS only. */
std::string prepare_spoken_text(const std::string& text);

/** Write 16-bit mono PCM WAV bytes from float32 samples (peak-normalized to -1.5 dBFS). */
std::vector<uint8_t> float32_to_wav_bytes(const std::vector<float>& samples, int sample_rate = 24000);

/** Write 16-bit mono PCM WAV bytes from raw PCM16 bytes. */
std::vector<uint8_t> pcm16_to_wav_bytes(const uint8_t* pcm, size_t pcm_bytes, int sample_rate = 24000);

/** Native C++ Kokoro-82M INT8 ONNX + eSpeak-NG anime-dub TTS engine. */
class KokoroTTS {
public:
    static KokoroTTS& instance();

    bool init();
    bool available();
    /** Reset cached init state so newly downloaded/imported Kokoro model activates without restart. */
    void reload();

    /** Synthesize line to cached WAV file in out_dir, returning path to WAV file. */
    std::string synthesize_to_file(const ScriptLine& line, const CastMember& member,
                                   const std::string& out_dir, const std::string& panel_mood = "");

    /** Synthesize a sample preview line for a voice_id. */
    std::string preview_voice_to_file(const std::string& voice_id, const std::string& out_dir);

    /** Direct synthesis returning float32 audio samples at 24000 Hz. */
    std::vector<float> synthesize_samples(const std::string& spoken_text,
                                          const std::vector<std::pair<std::string, float>>& blend,
                                          float speed);

private:
    KokoroTTS() = default;
};

}  // namespace koma
