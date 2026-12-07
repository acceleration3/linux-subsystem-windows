#pragma once

#include <string_view>

namespace lsw::agent::system {
// The Microsoft Basic Display Driver's root-enumerated adapter (ROOT\BASICDISPLAY), which drives
// a firmware framebuffer no other driver owns.
class BasicDisplayPlan {
public:
    BasicDisplayPlan() = delete;

    // `adapter_path` as DisplayConfigGetDeviceInfo names it, e.g.
    // \\?\ROOT#BasicDisplay#0000#{5b45201d-f2f2-4f3b-85bb-30ff1f953599}.
    [[nodiscard]] static bool basic_adapter(std::wstring_view adapter_path);
};

}  // namespace lsw::agent::system
