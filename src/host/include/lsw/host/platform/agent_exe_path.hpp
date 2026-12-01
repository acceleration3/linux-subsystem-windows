#pragma once

#include <QString>

namespace lsw::host::platform {
class AgentExePath {
public:
    AgentExePath() = delete;

    static constexpr const char* kWingetMetadataFile = "Microsoft.Management.Deployment.winmd";

    [[nodiscard]] static QString locate();

    // winget's COM API metadata, which lsw-agent.exe --winget needs beside it: $LSW_WINGET_METADATA,
    // else the file next to the agent locate() finds (the agent build copies it there, the install
    // puts it beside the agent). Empty when there is none.
    [[nodiscard]] static QString winget_metadata();
};

}
