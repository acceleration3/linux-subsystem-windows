#pragma once

#include <string>
#include <vector>

namespace lsw::agent::core {
struct CommandLine {
    enum class Mode { Foreground, Service, SessionHelper, Winget };

    Mode mode = Mode::Foreground;
    std::wstring pipe;
    // --winget: everything after it, for lsw::winget::WingetMode.
    std::vector<std::wstring> winget_args;
    std::wstring error;

    [[nodiscard]] static CommandLine parse(const std::vector<std::wstring>& args);
};

}
