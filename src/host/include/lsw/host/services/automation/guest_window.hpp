#pragma once

#include <QPoint>
#include <QRect>
#include <QString>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>

namespace lsw::host::services::automation {

// One row of the agent's list_windows. bounds is the window's visible frame in desktop pixels:
// x, y, width and height from an agent with window_rects, and screen_x, screen_y, client_w and
// client_h (the same frame, under older names) from one without. The client area's origin and
// whether the window is in the foreground only come from an agent with window_rects.
struct GuestWindow {
    std::uint64_t hwnd = 0;
    std::uint32_t pid = 0;
    std::uint32_t root_pid = 0;
    QString title;
    QString exe_path;
    QRect bounds;
    std::optional<QPoint> client_origin;
    bool minimized = false;
    bool maximized = false;
    std::optional<bool> foreground;
    nlohmann::json row;

    [[nodiscard]] static std::optional<GuestWindow> from_json(const nlohmann::json& row);

    // The agent's row, with x, y, width and height filled in for an agent without window_rects.
    [[nodiscard]] nlohmann::json to_json() const;

    // "Untitled - Notepad" (0x1a2b, notepad.exe)
    [[nodiscard]] QString label() const;
};

}  // namespace lsw::host::services::automation
