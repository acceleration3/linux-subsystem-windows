#pragma once

#include <string>

namespace lsw::agent::pkg {
// The PowerShell that installs App Installer (winget) for the logged-on user from the latest
// microsoft/winget-cli release on GitHub, with the VCLibs and UI.Xaml packages it depends on.
class BootstrapScript {
public:
    BootstrapScript() = delete;

    [[nodiscard]] static std::string text();
};

}
