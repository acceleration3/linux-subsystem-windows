#pragma once

#include "lsw/agent/win/pixel_rect.hpp"

#include <nlohmann/json_fwd.hpp>
#include <optional>

namespace lsw::agent::win {
// window_command "move": where a window's visible bounds go. A side the request leaves out keeps
// its value.
class WindowMove {
public:
    explicit WindowMove(const nlohmann::json& params);

    [[nodiscard]] PixelRect visible_from(const PixelRect& now) const noexcept;

    // SetWindowPos places the whole window, whose invisible resize borders lie outside its visible
    // bounds; the borders keep their size.
    [[nodiscard]] static PixelRect outer_for(const PixelRect& visible, const PixelRect& outer_now,
                                             const PixelRect& visible_now) noexcept;

private:
    std::optional<int> x_;
    std::optional<int> y_;
    std::optional<int> width_;
    std::optional<int> height_;
};

}  // namespace lsw::agent::win
