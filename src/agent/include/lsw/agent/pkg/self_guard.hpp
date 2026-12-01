#pragma once

#include <string_view>

namespace lsw::agent::pkg {
// LSW's own guest pieces (its agent, its drivers, accel-virt's): never uninstalled from Packages.
class SelfGuard {
public:
    SelfGuard() = delete;

    [[nodiscard]] static bool is_own(std::string_view id, std::string_view name,
                                     std::string_view publisher);
};

}
