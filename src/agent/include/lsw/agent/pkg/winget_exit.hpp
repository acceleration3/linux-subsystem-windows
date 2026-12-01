#pragma once

#include "lsw/agent/pkg/package_job.hpp"

#include <optional>
#include <string>
#include <string_view>

namespace lsw::agent::pkg {
struct ExitVerdict {
    ItemState state = ItemState::Failed;
    std::optional<std::string> message;
    std::optional<std::string> hresult;
    std::optional<std::string> reason;
};

// What winget's exit code (an APPINSTALLER_CLI_ERROR HRESULT, or an installer's own code passed
// through) means for an item.
class WingetExit {
public:
    WingetExit() = delete;

    [[nodiscard]] static ExitVerdict classify(int exit_code, std::string_view output,
                                              Action action, std::string_view account);

    [[nodiscard]] static std::optional<std::string_view> describe(unsigned int hresult);
    [[nodiscard]] static std::string hex(int code);
    [[nodiscard]] static bool refuses_elevation(int exit_code, std::string_view output);
};

}
