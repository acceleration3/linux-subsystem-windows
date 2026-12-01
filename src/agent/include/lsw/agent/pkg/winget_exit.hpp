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

    // installer_code: the installer's own exit code when the caller has it as a number (the COM
    // API gives it); otherwise it is read from winget.exe's output.
    [[nodiscard]] static ExitVerdict classify(int exit_code, std::string_view output,
                                              Action action, std::string_view account,
                                              std::optional<int> installer_code = std::nullopt);

    [[nodiscard]] static std::optional<std::string_view> describe(unsigned int hresult);
    [[nodiscard]] static std::string hex(int code);
    [[nodiscard]] static bool refuses_elevation(int exit_code, std::string_view output);
};

}
