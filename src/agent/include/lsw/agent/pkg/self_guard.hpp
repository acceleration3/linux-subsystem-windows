#pragma once

#include <optional>
#include <string>
#include <string_view>

namespace lsw::agent::pkg {
// What Packages never uninstalls: LSW's own guest pieces (its agent, its drivers, accel-virt's)
// and the third-party ones LSW installs and depends on (WinFsp for the shared folders, the
// virtio-win drivers and guest tools). Matched on winget ids and on the ARP display name and
// publisher.
class SelfGuard {
public:
    SelfGuard() = delete;

    // Why the uninstall is refused, or nothing when it may go ahead.
    [[nodiscard]] static std::optional<std::string> refusal(std::string_view id,
                                                            std::string_view name,
                                                            std::string_view publisher);
};

}
