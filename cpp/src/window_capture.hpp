#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "image.hpp"

namespace koma {

struct CapWindow {
    uint64_t id = 0;
    std::string title;
    std::string app;
    int width = 0;
    int height = 0;
    bool browser = false;
};

/** Visible, non-minimized top-level windows the user can listen to (our own window is excluded). */
std::vector<CapWindow> list_capture_windows();

/** Capture the client area of a window (hwnd_id==0 -> primary screen) without stealing focus.
 *  crop_top < 0 => auto (trims browser tabs + address bar of non-fullscreen browsers).
 */
ImageBGR capture_window(uint64_t hwnd_id, int crop_top, std::string* err = nullptr);

}  // namespace koma
