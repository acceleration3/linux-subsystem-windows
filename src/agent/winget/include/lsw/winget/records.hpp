#pragma once

#include <chrono>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lsw::winget {
// What the COM API says about one package, in plain values.
struct PackageRecord {
    std::string id;
    std::string name;
    std::string source;
    std::string installed_version;
    std::string latest_version;
    std::string scope;
    std::string location;
    std::string publisher;
    std::string installer_type;
    std::vector<std::string> versions;
    // find: the field the query matched (id, name, moniker, command, tag), as winget search's
    // Match column says it.
    std::string match;
    bool installed = false;
    bool update_available = false;

    // show: the default version's manifest and which installers apply.
    bool detailed = false;
    std::string description;
    std::string license;
    std::string license_url;
    std::string homepage;
    std::string release_notes_url;
    std::vector<std::string> tags;
    std::vector<std::string> scopes;
    std::vector<std::string> architectures;
};

enum class Operation { Install, Upgrade, Uninstall };

// One InstallProgress or UninstallProgress. Uninstall has no bytes and reports its progress as install.
struct ProgressRecord {
    Operation op = Operation::Install;
    int state = 0;
    std::uint64_t bytes_downloaded = 0;
    std::uint64_t bytes_required = 0;
    double download = 0.0;
    double install = 0.0;
};

struct ResultRecord {
    Operation op = Operation::Install;
    std::string id;
    std::string version;
    int status = 0;
    std::int32_t extended_error = 0;
    std::uint32_t installer_error = 0;
    bool reboot_required = false;
    bool cancelled = false;
    // An install of what is installed and current: nothing ran.
    bool already_installed = false;

    [[nodiscard]] bool ok() const noexcept { return !cancelled && !already_installed && status == 0; }
};

// The JSON lines lsw-agent.exe --winget writes, one object per line, each with a "type".
class Records {
public:
    Records() = delete;

    [[nodiscard]] static std::string hello(std::string_view api_version, std::string_view server);
    [[nodiscard]] static std::string package(const PackageRecord& p);
    [[nodiscard]] static std::string progress(const ProgressRecord& p);
    [[nodiscard]] static std::string result(const ResultRecord& r);
    [[nodiscard]] static std::string done(std::size_t count, bool truncated);
    [[nodiscard]] static std::string error(std::string_view stage, std::int32_t hresult, std::string_view message);

    [[nodiscard]] static std::string_view operation_name(Operation op);
    [[nodiscard]] static std::string_view install_status(int status);
    [[nodiscard]] static std::string_view uninstall_status(int status);
    [[nodiscard]] static std::string_view install_state(int state);
    [[nodiscard]] static std::string_view uninstall_state(int state);
    [[nodiscard]] static std::string_view connect_status(int status);
    [[nodiscard]] static std::string_view find_status(int status);
    [[nodiscard]] static std::string_view installed_scope(std::string_view metadata);
    [[nodiscard]] static std::string_view match_field(int field);
    [[nodiscard]] static std::string_view installer_type(int type);
    [[nodiscard]] static std::string hex(std::int32_t code);
};

// Lets a progress line through when the state changes, at the end, or at most every interval while
// the numbers move: the COM server reports far more often than anyone reads.
class ProgressThrottle {
public:
    using Clock = std::chrono::steady_clock;

    explicit ProgressThrottle(Clock::duration interval = std::chrono::milliseconds{250}) : interval_{interval} {}

    [[nodiscard]] bool admit(const ProgressRecord& p, Clock::time_point now);

private:
    Clock::duration interval_;
    Clock::time_point last_{};
    ProgressRecord previous_{};
    bool any_ = false;
};

}
