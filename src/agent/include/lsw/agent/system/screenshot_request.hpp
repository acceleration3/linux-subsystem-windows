#pragma once

#include "lsw/agent/win/image_codec.hpp"
#include "lsw/agent/win/pixel_rect.hpp"

#include <cstdint>
#include <nlohmann/json_fwd.hpp>
#include <optional>

namespace lsw::agent::system {
class ScreenshotRequest {
public:
    static constexpr int kDefaultQuality = 90;

    explicit ScreenshotRequest(const nlohmann::json& params);

    [[nodiscard]] std::uintptr_t window() const noexcept { return window_; }

    [[nodiscard]] bool occluded() const noexcept { return occluded_; }

    [[nodiscard]] bool cursor() const noexcept { return cursor_; }

    // What to capture of `limit`, in desktop pixels: the asked rect, which counts from `origin`
    // (the window's top-left, or the desktop's 0,0), clipped to `limit`; all of `limit` when no
    // rect is asked. Empty when the two do not meet.
    [[nodiscard]] win::PixelRect area(const win::PixelRect& limit, int origin_x,
                                      int origin_y) const noexcept;

    // The image for a capture of width x height: as small as max_width and max_height ask, with
    // the capture's aspect.
    [[nodiscard]] win::ImageCodec::Encoding encoding(int width, int height) const noexcept;

private:
    std::uintptr_t window_ = 0;
    std::optional<win::PixelRect> rect_;
    bool occluded_ = false;
    bool cursor_ = false;
    int max_width_ = 0;
    int max_height_ = 0;
    win::ImageCodec::Format format_ = win::ImageCodec::Format::Png;
    int quality_ = kDefaultQuality;
};

}  // namespace lsw::agent::system
