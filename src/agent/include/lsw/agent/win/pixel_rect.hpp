#pragma once

#include <nlohmann/json_fwd.hpp>

namespace lsw::agent::win {
struct PixelRect {
    int x = 0;
    int y = 0;
    int width = 0;
    int height = 0;

    [[nodiscard]] bool empty() const noexcept { return width <= 0 || height <= 0; }

    [[nodiscard]] PixelRect intersection(const PixelRect& other) const noexcept;

    [[nodiscard]] nlohmann::json json() const;

    [[nodiscard]] bool operator==(const PixelRect&) const noexcept = default;
};

}  // namespace lsw::agent::win
