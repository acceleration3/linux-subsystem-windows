#pragma once

#include <string>

namespace lsw::agent::win {
// The desktop that receives keyboard and mouse input in this session.
class InputDesktop {
public:
    static constexpr const char* kUser = "Default";

    InputDesktop() = delete;

    // "Default" for the user's; "Winlogon" while a UAC prompt or the lock screen holds the input;
    // empty when Windows does not say.
    [[nodiscard]] static std::string name();
};

}  // namespace lsw::agent::win
