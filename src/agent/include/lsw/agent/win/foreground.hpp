#pragma once

#include <cstdint>

namespace lsw::agent::win {
// Brings a window to the foreground from a process the user is not typing into.
class Foreground {
public:
    Foreground() = delete;

    // True when the window, or a window it owns (its modal dialog), is in the foreground after.
    [[nodiscard]] static bool bring(std::uintptr_t hwnd);

    [[nodiscard]] static std::uintptr_t current();
};

}  // namespace lsw::agent::win
