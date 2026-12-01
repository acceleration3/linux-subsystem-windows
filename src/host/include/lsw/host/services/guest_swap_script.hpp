#pragma once

#include <string>

namespace lsw::host::services {
class GuestSwapScript {
public:
    static constexpr const char* kAgentFile = "lsw-guest-agent.exe";
    static constexpr const char* kMirrorFile = "remotewin-guest.exe";
    static constexpr const char* kMetadataFile = "Microsoft.Management.Deployment.winmd";
    static constexpr const char* kGuestAgent = "C:\\ProgramData\\LSW\\lsw-agent.exe";
    static constexpr const char* kGuestMirror = "C:\\ProgramData\\LSW\\remotewin-guest.exe";
    // winget's COM API metadata, which lsw-agent.exe --winget reads beside itself.
    static constexpr const char* kGuestMetadata = "C:\\ProgramData\\LSW\\Microsoft.Management.Deployment.winmd";

    GuestSwapScript(unsigned short port, bool with_mirror, bool with_metadata = false) noexcept
        : port_(port), with_mirror_(with_mirror), with_metadata_(with_metadata) {}

    [[nodiscard]] std::string text() const;

private:
    unsigned short port_;
    bool with_mirror_;
    bool with_metadata_;
};

}
