#pragma once

#include <optional>
#include <string>

#include "image.hpp"

namespace koma {

struct PanelVisualTraits {
    std::string gender = "neutral";       // male | female | neutral
    std::string age_group = "teen";       // child | teen | adult | elder
    float male_score = 0.0f;
    float female_score = 0.0f;
    float solo_score = 0.0f;
    float multi_score = 0.0f;
    std::optional<std::string> visual_emotion;
    std::string scene_ambience = "quiet_indoor";
    std::optional<std::string> scene_sfx_label;
    std::optional<std::string> scene_sfx_cue;
    bool available = false;

    bool single_character() const;
    std::string archetype() const;
};

/** Initialize WD-ViT-Tagger-v3 INT8 ONNX model lazily (or explicitly at startup). */
bool init_panel_vision();
bool panel_vision_available();
/** Reset cached init state so newly downloaded/imported WD-ViT models load immediately. */
void reset_panel_vision();

/** Classify character gender, age, facial emotion, scene ambience, and visual SFX in a panel crop. */
PanelVisualTraits analyze_panel_visuals(const ImageBGR& panel_bgr);

}  // namespace koma
