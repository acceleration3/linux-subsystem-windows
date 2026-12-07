#include "lsw/agent/win/window_move.hpp"

#include "lsw/linkproto/commands.hpp"

#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>

namespace lsw::agent::win {

namespace {
std::optional<int> whole(const nlohmann::json& params, const char* name) {
    const auto found = params.find(name);
    if (found == params.end()) {
        return std::nullopt;
    }
    if (!found->is_number_integer()) {
        throw std::invalid_argument(std::string{linkproto::cmd::kWindowCommand} + ": " + name +
                                    " is not a whole number");
    }
    return found->get<int>();
}

std::optional<int> side(const nlohmann::json& params, const char* name) {
    const auto value = whole(params, name);
    if (value && *value <= 0) {
        throw std::invalid_argument(std::string{linkproto::cmd::kWindowCommand} + ": " + name +
                                    " must be positive");
    }
    return value;
}

}  // namespace

WindowMove::WindowMove(const nlohmann::json& params)
    : x_(whole(params, "x")), y_(whole(params, "y")), width_(side(params, "width")),
      height_(side(params, "height")) {
    if (!x_ && !y_ && !width_ && !height_) {
        throw std::invalid_argument(std::string{linkproto::cmd::kWindowCommand} +
                                    ": move needs x, y, width or height");
    }
}

PixelRect WindowMove::visible_from(const PixelRect& now) const noexcept {
    return {x_.value_or(now.x), y_.value_or(now.y), width_.value_or(now.width),
            height_.value_or(now.height)};
}

PixelRect WindowMove::outer_for(const PixelRect& visible, const PixelRect& outer_now,
                                const PixelRect& visible_now) noexcept {
    const int left = visible_now.x - outer_now.x;
    const int top = visible_now.y - outer_now.y;
    const int right = (outer_now.x + outer_now.width) - (visible_now.x + visible_now.width);
    const int bottom = (outer_now.y + outer_now.height) - (visible_now.y + visible_now.height);
    return {visible.x - left, visible.y - top, visible.width + left + right,
            visible.height + top + bottom};
}

}  // namespace lsw::agent::win
