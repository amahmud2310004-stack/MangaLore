#pragma once

#include <functional>
#include <string>
#include <vector>

#include "image.hpp"
#include "models.hpp"

namespace koma {

/** Initialize PP-OCRv5 ONNX sessions (det + en rec + optional multilingual server rec) & lexicons. */
bool init_local_ocr();
bool local_ocr_available();
bool japanese_sfx_ocr_available();
/** Reset cached OCR init flags so newly downloaded Japanese SFX or OCR models load immediately. */
void reset_local_ocr();

/** Stream PanelScripts incrementally in reading order:
 *  Runs whole-page PP-OCRv5 and whole-page WD-ViT scene baseline in parallel,
 *  then calls `on_panel(panel_script)` as soon as each panel completes.
 */
void run_ocr_page_streaming(const ImageBGR& page_bgr, const std::vector<Panel>& panels,
                            const std::string& direction,
                            const std::function<void(const PanelScript&)>& on_panel);

/** Convenience synchronous wrapper returning all panel scripts for a page. */
std::vector<PanelScript> ocr_page_to_scripts(const ImageBGR& page_bgr, const std::vector<Panel>& panels,
                                             const std::string& direction = "rtl");

/** Single-panel OCR fallback. */
PanelScript ocr_panel_to_script(const ImageBGR& crop_bgr, int panel_index, const std::string& direction = "rtl");

}  // namespace koma
