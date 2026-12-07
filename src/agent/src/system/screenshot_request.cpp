#include "lsw/agent/system/screenshot_request.hpp"

#include "lsw/linkproto/commands.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>

namespace lsw::agent::system {

namespace {
[[noreturn]] void refuse(const std::string& why) {
    throw std::invalid_argument(std::string{linkproto::cmd::kScreenshot} + ": " + why);
}

int whole(const nlohmann::json& object, const char* name, int fallback) {
    const auto found = object.find(name);
    if (found == object.end()) {
        return fallback;
    }
    if (!found->is_number_integer()) {
        refuse(std::string{name} + " is not a whole number");
    }
    return found->get<int>();
}

bool flag(const nlohmann::json& params, const char* name) {
    const auto found = params.find(name);
    if (found == params.end()) {
        return false;
    }
    if (!found->is_boolean()) {
        refuse(std::string{name} + " is not true or false");
    }
    return found->get<bool>();
}

win::PixelRect rect_of(const nlohmann::json& rect) {
    if (!rect.is_object()) {
        refuse("rect is not an object");
    }
    const win::PixelRect asked{whole(rect, "x", 0), whole(rect, "y", 0), whole(rect, "width", 0),
                               whole(rect, "height", 0)};
    if (asked.empty()) {
        refuse("rect needs a positive width and height");
    }
    return asked;
}

win::ImageCodec::Format format_of(const nlohmann::json& params) {
    const auto found = params.find("format");
    if (found == params.end() || *found == "png") {
        return win::ImageCodec::Format::Png;
    }
    if (*found == "jpeg") {
        return win::ImageCodec::Format::Jpeg;
    }
    refuse("format is png or jpeg");
}

}  // namespace

ScreenshotRequest::ScreenshotRequest(const nlohmann::json& params) {
    if (!params.is_object()) {
        return;
    }
    if (const auto found = params.find("window"); found != params.end()) {
        if (!found->is_number_integer() || found->get<std::int64_t>() < 0) {
            refuse("window is not a window handle");
        }
        window_ = static_cast<std::uintptr_t>(found->get<std::uint64_t>());
    }
    if (const auto found = params.find("rect"); found != params.end()) {
        rect_ = rect_of(*found);
    }
    occluded_ = flag(params, "occluded");
    if (occluded_ && window_ == 0) {
        refuse("occluded needs a window");
    }
    cursor_ = flag(params, "cursor");
    max_width_ = std::max(whole(params, "max_width", 0), 0);
    max_height_ = std::max(whole(params, "max_height", 0), 0);
    format_ = format_of(params);
    quality_ = std::clamp(whole(params, "quality", kDefaultQuality), 1, 100);
}

win::PixelRect ScreenshotRequest::area(const win::PixelRect& limit, int origin_x,
                                       int origin_y) const noexcept {
    if (!rect_) {
        return limit;
    }
    const auto from = [](int origin, int offset) {
        return static_cast<int>(
            std::clamp(static_cast<long long>(origin) + offset,
                       static_cast<long long>(std::numeric_limits<int>::min()),
                       static_cast<long long>(std::numeric_limits<int>::max())));
    };
    const win::PixelRect asked{from(origin_x, rect_->x), from(origin_y, rect_->y), rect_->width,
                               rect_->height};
    return limit.intersection(asked);
}

win::ImageCodec::Encoding ScreenshotRequest::encoding(int width, int height) const noexcept {
    double scale = 1.0;
    if (max_width_ > 0 && width > max_width_) {
        scale = std::min(scale, static_cast<double>(max_width_) / width);
    }
    if (max_height_ > 0 && height > max_height_) {
        scale = std::min(scale, static_cast<double>(max_height_) / height);
    }
    win::ImageCodec::Encoding out;
    out.format = format_;
    out.quality = quality_;
    out.width = std::max(1, static_cast<int>(std::lround(width * scale)));
    out.height = std::max(1, static_cast<int>(std::lround(height * scale)));
    return out;
}

}  // namespace lsw::agent::system
