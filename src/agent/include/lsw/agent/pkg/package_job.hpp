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
    std::optional<int> exit_code;
    std::optional<std::string> hresult;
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
