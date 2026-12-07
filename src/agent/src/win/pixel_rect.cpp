#include "lsw/agent/win/pixel_rect.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>

namespace lsw::agent::win {

PixelRect PixelRect::intersection(const PixelRect& other) const noexcept {
    const long long left = std::max<long long>(x, other.x);
    const long long top = std::max<long long>(y, other.y);
    const long long right =
        std::min(static_cast<long long>(x) + width, static_cast<long long>(other.x) + other.width);
    const long long bottom = std::min(static_cast<long long>(y) + height,
                                      static_cast<long long>(other.y) + other.height);
    if (right <= left || bottom <= top) {
        return {};
    }
    return {static_cast<int>(left), static_cast<int>(top), static_cast<int>(right - left),
            static_cast<int>(bottom - top)};
}

nlohmann::json PixelRect::json() const {
    return {{"x", x}, {"y", y}, {"width", width}, {"height", height}};
}

}  // namespace lsw::agent::win
