#pragma once

#include <cstddef>
#include <optional>
#include <string_view>
#include <vector>

namespace lsw::agent::system {
// boot_display: the boot framebuffer the manager adds (ramfb) is driven by the Microsoft Basic
// Display Driver, whose root-enumerated adapter is ROOT\BASICDISPLAY, and Windows extends the
// desktop onto it. The plan keeps its monitor off while another monitor is on.
class BasicDisplayPlan {
public:
    // An active display path: whether the Basic Display Driver drives it, and where its source
    // sits on the desktop.
    struct Path {
        bool basic_display = false;
        int x = 0;
        int y = 0;
    };

    // The paths to keep, and how far to move their sources so one of them is at the desktop's
    // origin, where the primary monitor is.
    struct Plan {
        std::vector<std::size_t> keep;
        int shift_x = 0;
        int shift_y = 0;

        [[nodiscard]] bool operator==(const Plan&) const = default;
    };

    BasicDisplayPlan() = delete;

    // `adapter_path` as DisplayConfigGetDeviceInfo names it, e.g.
    // \\?\ROOT#BasicDisplay#0000#{5b45201d-f2f2-4f3b-85bb-30ff1f953599}.
    [[nodiscard]] static bool basic_adapter(std::wstring_view adapter_path);

    // Nothing to do when no active path is the Basic Display Driver's, and nothing either when
    // only its paths are active (safe mode, a GPU driver that did not start): that monitor is
    // then the only one the user has.
    [[nodiscard]] static std::optional<Plan> without_basic(const std::vector<Path>& active);
};

}  // namespace lsw::agent::system
