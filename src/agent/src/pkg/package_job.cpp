#include "lsw/agent/pkg/package_job.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace lsw::agent::pkg {

namespace {

constexpr std::array<std::pair<ItemState, std::string_view>, 7> kStates{{
    {ItemState::Queued, "queued"},
    {ItemState::Downloading, "downloading"},
    {ItemState::Installing, "installing"},
    {ItemState::Done, "done"},
    {ItemState::Failed, "failed"},
    {ItemState::Cancelled, "cancelled"},
    {ItemState::RestartNeeded, "restart_needed"},
}};

constexpr std::array<std::pair<Action, std::string_view>, 3> kActions{{
    {Action::Install, "install"},
    {Action::Upgrade, "upgrade"},
    {Action::Uninstall, "uninstall"},
}};

template <class T>
nlohmann::json optional_json(const std::optional<T>& v) {
    return v ? nlohmann::json(*v) : nlohmann::json(nullptr);
}

template <class T>
std::optional<T> optional_from(const nlohmann::json& j, const char* key) {
    const auto it = j.find(key);
    if (it == j.end() || it->is_null()) {
        return std::nullopt;
    }
    try {
        return it->get<T>();
    } catch (const nlohmann::json::exception&) {
        return std::nullopt;
    }
}

}

std::string_view state_name(ItemState state) {
    for (const auto& [s, name] : kStates) {
        if (s == state) {
            return name;
        }
    }
    return "failed";
}

std::optional<ItemState> state_from_name(std::string_view name) {
    for (const auto& [s, n] : kStates) {
        if (n == name) {
            return s;
        }
    }
    return std::nullopt;
}

bool finished(ItemState state) {
    return state == ItemState::Done || state == ItemState::Failed ||
           state == ItemState::Cancelled || state == ItemState::RestartNeeded;
}

std::string_view action_name(Action action) {
    for (const auto& [a, name] : kActions) {
        if (a == action) {
            return name;
        }
    }
    return "install";
}

std::optional<Action> action_from_name(std::string_view name) {
    for (const auto& [a, n] : kActions) {
        if (n == name) {
            return a;
        }
    }
    return std::nullopt;
}

nlohmann::json PackageItem::to_json() const {
    nlohmann::json j = {
        {"id", id},
        {"name", name},
        {"action", action_name(action)},
        {"version", optional_json(version)},
        {"state", state_name(state)},
        {"bytes", optional_json(bytes)},
        {"total_bytes", optional_json(total_bytes)},
        {"message", optional_json(message)},
        {"reason", optional_json(reason)},
        {"exit_code", optional_json(exit_code)},
        {"hresult", optional_json(hresult)},
        {"started_at", optional_json(started_at)},
        {"finished_at", optional_json(finished_at)},
        {"bytes_per_second", optional_json(bytes_per_second)},
    };
    if (scope) {
        j["scope"] = *scope;
    }
    return j;
}

PackageItem PackageItem::from_json(const nlohmann::json& j) {
    PackageItem item;
    item.id = j.value("id", std::string{});
    item.name = j.value("name", item.id);
    item.action = action_from_name(j.value("action", std::string{})).value_or(Action::Install);
    item.version = optional_from<std::string>(j, "version");
    item.source = optional_from<std::string>(j, "source");
    item.state = state_from_name(j.value("state", std::string{})).value_or(ItemState::Failed);
    item.bytes = optional_from<std::uint64_t>(j, "bytes");
    item.total_bytes = optional_from<std::uint64_t>(j, "total_bytes");
    item.message = optional_from<std::string>(j, "message");
    item.exit_code = optional_from<int>(j, "exit_code");
    item.hresult = optional_from<std::string>(j, "hresult");
    item.reason = optional_from<std::string>(j, "reason");
    item.started_at = optional_from<std::string>(j, "started_at");
    item.finished_at = optional_from<std::string>(j, "finished_at");
    item.scope = optional_from<std::string>(j, "scope");
    item.kind = j.value("kind", std::string{"winget"});
    return item;
}

bool PackageJob::done() const {
    return std::all_of(items.begin(), items.end(),
                       [](const PackageItem& i) { return finished(i.state); });
}

nlohmann::json PackageJob::to_json() const {
    nlohmann::json list = nlohmann::json::array();
    for (const auto& item : items) {
        list.push_back(item.to_json());
    }
    return {
        {"job", job},
        {"origin", origin},
        {"scope", optional_json(scope)},
        {"started_at", started_at},
        {"finished_at", optional_json(finished_at)},
        {"items", std::move(list)},
    };
}

nlohmann::json PackageJob::to_disk() const {
    nlohmann::json j = to_json();
    j["interactive"] = interactive;
    for (std::size_t i = 0; i < items.size(); ++i) {
        j["items"][i]["source"] = optional_json(items[i].source);
        j["items"][i]["kind"] = items[i].kind;
    }
    return j;
}

PackageJob PackageJob::from_json(const nlohmann::json& j) {
    PackageJob job;
    job.job = j.value("job", std::string{});
    job.origin = j.value("origin", std::string{"manager"});
    job.scope = optional_from<std::string>(j, "scope");
    job.interactive = j.value("interactive", false);
    job.started_at = j.value("started_at", std::string{});
    job.finished_at = optional_from<std::string>(j, "finished_at");
    if (const auto it = j.find("items"); it != j.end() && it->is_array()) {
        for (const auto& item : *it) {
            job.items.push_back(PackageItem::from_json(item));
        }
    }
    return job;
}

}
