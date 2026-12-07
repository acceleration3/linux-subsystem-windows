#pragma once

#include "lsw/agent/win/discovered_window.hpp"
#include "lsw/agent/win/pixel_rect.hpp"
#include "lsw/agent/win/window_move.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace lsw::agent::win {
class Window {
public:
    [[nodiscard]] static std::vector<DiscoveredWindow> enumerate();

    [[nodiscard]] static std::optional<DiscoveredWindow> describe(std::uintptr_t hwnd);

    [[nodiscard]] static bool task_window(std::uintptr_t hwnd);

    [[nodiscard]] static bool close_window(std::uintptr_t hwnd);

    [[nodiscard]] static bool system_command(std::uintptr_t hwnd,
                                             const std::string& command);

    // Restores a minimized window and brings it to the foreground; returns the foreground window
    // after, and throws std::runtime_error when that is neither the window nor its dialog.
    [[nodiscard]] static std::uintptr_t focus(std::uintptr_t hwnd);

    // Restores a minimized or maximized window, then moves its visible bounds; returns them as they
    // are after, which the application may have limited.
    [[nodiscard]] static PixelRect move(std::uintptr_t hwnd, const WindowMove& move);

    // The visible bounds of a window on show; throws std::runtime_error when there is no such
    // window, or it is hidden or minimized.
    [[nodiscard]] static PixelRect shown_bounds(std::uintptr_t hwnd);
};

}
