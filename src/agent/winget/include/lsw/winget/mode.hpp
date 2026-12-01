#pragma once

#include <string>
#include <vector>

namespace lsw::winget {
// lsw-agent.exe --winget <command> ...: the Windows Package Manager's COM API as JSON lines on
// stdout, so the agent reads typed results and progress whatever language Windows speaks. The
// agent starts it as the logged-on user, unelevated: the out-of-process server serves neither
// SYSTEM nor an elevated token (0x80040154).
class WingetMode {
public:
    WingetMode() = delete;

    static constexpr const wchar_t* kFlag = L"--winget";
    // The API's metadata, next to the exe. Without it an unpackaged process cannot marshal the
    // API's interfaces (QueryInterface fails with 0x80073D54), so the mode exits 3 at once.
    static constexpr const wchar_t* kMetadataFile = L"Microsoft.Management.Deployment.winmd";

    // Exit codes, as RequestParser::usage() lists them.
    static constexpr int kDone = 0;
    static constexpr int kFailed = 1;
    static constexpr int kUsage = 2;
    static constexpr int kUnavailable = 3;
    static constexpr int kCancelled = 4;

    // args are what follows --winget.
    [[nodiscard]] static int run(const std::vector<std::wstring>& args);
};

}
