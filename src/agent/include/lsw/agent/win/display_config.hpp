#pragma once

#include <cstddef>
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

private:
    std::vector<DISPLAYCONFIG_PATH_INFO> paths_;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes_;
};

}  // namespace lsw::agent::win
