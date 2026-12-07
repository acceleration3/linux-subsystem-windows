#include "lsw/agent/rpc/auto_register.hpp"
#include "lsw/agent/rpc/handler.hpp"
#include "lsw/agent/system/screenshot_request.hpp"
#include "lsw/agent/util/base64.hpp"
#include "lsw/agent/win/display_layout.hpp"
#include "lsw/agent/win/image_codec.hpp"
#include "lsw/agent/win/input_desktop.hpp"
#include "lsw/agent/win/screen_capture.hpp"
#include "lsw/agent/win/window.hpp"
#include "lsw/linkproto/commands.hpp"

#include <cstddef>
#include <stdexcept>
#include <string>

namespace lsw::agent::rpc::handlers {

namespace {
// The reply passes the session helper's pipe, which takes messages up to 16 MiB, as base64.
constexpr std::size_t kMostImageBytes = 11U * 1024U * 1024U;

win::PixelRect area_of(const system::ScreenshotRequest& request) {
    const win::PixelRect desktop = win::DisplayLayout::virtual_screen();
    if (request.window() == 0) {
        const win::PixelRect area = request.area(desktop, 0, 0);
        if (area.empty()) {
            throw std::runtime_error("the asked rect is outside the desktop");
        }
        return area;
    }
    const win::PixelRect bounds = win::Window::shown_bounds(request.window());
    const win::PixelRect limit = request.occluded() ? bounds : bounds.intersection(desktop);
    const win::PixelRect area = request.area(limit, bounds.x, bounds.y);
    if (area.empty()) {
        throw std::runtime_error(request.occluded() ? "the asked rect is outside the window"
                                                    : "the asked part of the window is off the "
                                                      "screen; ask for occluded to capture it");
    }
    return area;
}

nlohmann::json capture(const system::ScreenshotRequest& request) {
    const win::PixelRect area = area_of(request);
    if (!request.occluded()) {
        const std::string desktop = win::InputDesktop::name();
        if (desktop != win::InputDesktop::kUser) {
            throw std::runtime_error("the screen shows the " +
                                     (desktop.empty() ? std::string{"unknown"} : desktop) +
                                     " desktop (a UAC prompt or the lock screen), not the user's");
        }
    }
    win::ScreenCapture shot{area};
    if (request.occluded()) {
        shot.print_window(request.window());
    } else {
        shot.copy_screen();
    }
    if (request.cursor()) {
        shot.draw_pointer();
    }
    const win::ImageCodec::Encoding encoding = request.encoding(area.width, area.height);
    const auto image = win::ImageCodec::encode(shot.pixels(), area.width, area.height, encoding);
    if (image.empty()) {
        throw std::runtime_error("the image could not be encoded");
    }
    if (image.size() > kMostImageBytes) {
        throw std::runtime_error("the image is " + std::to_string(image.size()) +
                                 " bytes, more than a reply carries; ask for max_width, "
                                 "max_height or jpeg");
    }
    return {
        {"ok", true},
        {"format", encoding.format == win::ImageCodec::Format::Jpeg ? "jpeg" : "png"},
        {"width", encoding.width},
        {"height", encoding.height},
        {"x", area.x},
        {"y", area.y},
        {"source_width", area.width},
        {"source_height", area.height},
        {"data", util::Base64::encode(image)},
    };
}

}  // namespace

struct ScreenshotHandler : RpcHandler {
    nlohmann::json handle(const nlohmann::json& params, RpcContext&) override {
        const system::ScreenshotRequest request{params};
        try {
            return capture(request);
        } catch (const std::runtime_error& e) {
            return {{"ok", false}, {"error", e.what()}};
        }
    }

    [[nodiscard]] std::string summarize(const nlohmann::json& reply) const override {
        if (!reply.value("ok", false)) {
            return "refused: " + reply.value("error", std::string{});
        }
        return reply.value("format", std::string{}) + " " +
               std::to_string(reply.value("width", 0)) + "x" +
               std::to_string(reply.value("height", 0)) + " of " +
               std::to_string(reply.value("source_width", 0)) + "x" +
               std::to_string(reply.value("source_height", 0)) + " at " +
               std::to_string(reply.value("x", 0)) + "," + std::to_string(reply.value("y", 0)) +
               ", " + std::to_string(reply.value("data", std::string{}).size()) + "B base64";
    }

    [[nodiscard]] Placement placement() const override { return Placement::UserSession; }
};

}  // namespace lsw::agent::rpc::handlers

LSW_REGISTER_RPC(lsw::agent::rpc::handlers::ScreenshotHandler, ::lsw::linkproto::cmd::kScreenshot)
