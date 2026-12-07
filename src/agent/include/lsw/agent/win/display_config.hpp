#pragma once

#include "lsw/agent/system/basic_display_plan.hpp"
#include "lsw/agent/win/pixel_rect.hpp"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>
#include <windows.h>

namespace lsw::agent::win {
// The display paths Windows drives now (QueryDisplayConfig with QDC_ONLY_ACTIVE_PATHS): which
// source (a desktop area, \\.\DISPLAYn) shows on which target (a monitor) through which adapter.
class DisplayConfig {
public:
    // Empty when Windows does not answer.
    [[nodiscard]] static DisplayConfig active();

    [[nodiscard]] const std::vector<DISPLAYCONFIG_PATH_INFO>& paths() const noexcept {
        return paths_;
    }

    [[nodiscard]] std::wstring gdi_name(std::size_t path) const;

    [[nodiscard]] std::wstring adapter_path(std::size_t path) const;

    [[nodiscard]] bool basic_display(std::size_t path) const;

    // Where the path's source sits on the desktop.
    [[nodiscard]] std::optional<PixelRect> source_rect(std::size_t path) const;

    // Applies the plan's paths, their sources moved by its shift, and saves the result as the
    // configuration Windows restores for this set of monitors; returns SetDisplayConfig's result.
    [[nodiscard]] long apply(const system::BasicDisplayPlan::Plan& plan) const;

private:
    std::vector<DISPLAYCONFIG_PATH_INFO> paths_;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes_;
};

}  // namespace lsw::agent::win
