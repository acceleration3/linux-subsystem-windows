#pragma once

#include <string_view>

namespace lsw::agent::system {
// boot_display: the boot framebuffer the manager adds (ramfb) is driven by the Microsoft Basic
// Display Driver, whose root-enumerated adapter is ROOT\BASICDISPLAY.
class BasicDisplayPlan {
public:
    BasicDisplayPlan() = delete;

    // `adapter_path` as DisplayConfigGetDeviceInfo names it, e.g.
    // \\?\ROOT#BasicDisplay#0000#{5b45201d-f2f2-4f3b-85bb-30ff1f953599}.
    [[nodiscard]] static bool basic_adapter(std::wstring_view adapter_path);
};

}  // namespace lsw::agent::system
