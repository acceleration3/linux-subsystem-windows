#pragma once

#include "lsw/agent/win/pixel_rect.hpp"

#include <nlohmann/json.hpp>

namespace lsw::agent::win {
// Where this session's monitors are on its desktop, in physical pixels.
class DisplayLayout {
public:
    DisplayLayout() = delete;

    [[nodiscard]] static PixelRect virtual_screen();

    // display_layout's reply: the virtual screen, each monitor, the pointer and the input desktop.
    [[nodiscard]] static nlohmann::json describe();
};

}  // namespace lsw::agent::win
