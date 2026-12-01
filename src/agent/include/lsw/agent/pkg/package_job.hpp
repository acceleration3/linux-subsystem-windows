#pragma once

#include <nlohmann/json.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lsw::agent::pkg {
enum class ItemState { Queued, Downloading, Installing, Done, Failed, Cancelled, RestartNeeded };

enum class Action { Install, Upgrade, Uninstall };

[[nodiscard]] std::string_view state_name(ItemState state);
[[nodiscard]] std::optional<ItemState> state_from_name(std::string_view name);
[[nodiscard]] bool finished(ItemState state);
[[nodiscard]] std::string_view action_name(Action action);
[[nodiscard]] std::optional<Action> action_from_name(std::string_view name);

// The reason strings an item carries next to its message.
namespace reason {
inline constexpr const char* kRefusesElevation = "refuses_elevation";
inline constexpr const char* kRestartNeeded = "restart_needed";
inline constexpr const char* kNotFound = "not_found";
inline constexpr const char* kAgentRestarted = "agent_restarted";
inline constexpr const char* kCancelled = "cancelled";
inline constexpr const char* kSelfGuard = "self_guard";
inline constexpr const char* kUpToDate = "up_to_date";
inline constexpr const char* kAlreadyInstalled = "already_installed";
inline constexpr const char* kNoApplicableInstaller = "no_applicable_installer";
inline constexpr const char* kDownloadFailed = "download_failed";
inline constexpr const char* kHashMismatch = "hash_mismatch";
inline constexpr const char* kInUse = "in_use";
inline constexpr const char* kPinned = "pinned";
inline constexpr const char* kNoNetwork = "no_network";
inline constexpr const char* kDiskFull = "disk_full";
inline constexpr const char* kBlockedByPolicy = "blocked_by_policy";
inline constexpr const char* kInstallerFailed = "installer_failed";
inline constexpr const char* kWingetFailed = "winget_failed";
inline constexpr const char* kWingetMissing = "winget_missing";
inline constexpr const char* kNoUser = "no_user";
inline constexpr const char* kStartFailed = "start_failed";
}

struct PackageItem {
    std::string id;
    std::string name;
    Action action = Action::Install;
    std::optional<std::string> version;
    std::optional<std::string> source;
    ItemState state = ItemState::Queued;
    std::optional<std::uint64_t> bytes;
    std::optional<std::uint64_t> total_bytes;
    std::optional<std::string> message;
    // Machine-readable next to message: see Reason.
    std::optional<std::string> reason;
    std::optional<int> exit_code;
    std::optional<std::string> hresult;
    std::optional<std::string> started_at;
    std::optional<std::string> finished_at;
    std::optional<std::uint64_t> bytes_per_second;
    // The scope it runs in when the job names none: the op's, else the one it was found
    // installed in. On the wire only once known.
    std::optional<std::string> scope;
    // Not on the wire: how the item runs.
    std::string kind = "winget";

    [[nodiscard]] nlohmann::json to_json() const;
    [[nodiscard]] static PackageItem from_json(const nlohmann::json& j);
};

struct PackageJob {
    std::string job;
    std::string origin;
    std::optional<std::string> scope;
    bool interactive = false;
    std::string started_at;
    std::optional<std::string> finished_at;
    std::vector<PackageItem> items;

    [[nodiscard]] bool done() const;
    [[nodiscard]] nlohmann::json to_json() const;
    [[nodiscard]] nlohmann::json to_disk() const;
    [[nodiscard]] static PackageJob from_json(const nlohmann::json& j);
};

}
