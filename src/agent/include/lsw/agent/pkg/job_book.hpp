#pragma once

#include "lsw/agent/pkg/package_job.hpp"

#include <nlohmann/json.hpp>

#include <cstddef>
#include <functional>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace lsw::agent::pkg {
struct PackageOp {
    Action action = Action::Install;
    std::string id;
    std::optional<std::string> version;
    std::optional<std::string> source;
    // The scope the package is installed in, when the caller knows it (the host does, from
    // pkg_list): an upgrade or uninstall of a job without a scope runs in it.
    std::optional<std::string> scope;
};

// Every package job the agent knows, in the order they were started: their items' state
// machine, cancellation, the recovery after a restart, and what is kept on disk. Not thread
// safe: the service holds its lock around it.
class JobBook {
public:
    static constexpr std::size_t kKeepFinished = 20;
    static constexpr std::size_t kMostOps = 500;

    using Clock = std::function<std::string()>;

    explicit JobBook(Clock now);

    [[nodiscard]] static std::vector<PackageOp> parse_ops(const nlohmann::json& ops);
    [[nodiscard]] static std::optional<std::string> parse_scope(const nlohmann::json& params);

    [[nodiscard]] std::string add(const std::vector<PackageOp>& ops, std::optional<std::string> scope,
                                  bool interactive, std::string origin,
                                  const std::string& kind = "winget");

    [[nodiscard]] const PackageJob* find(const std::string& job) const;
    [[nodiscard]] PackageJob* find(const std::string& job);

    [[nodiscard]] std::optional<std::pair<std::string, std::size_t>> next_item() const;

    // Applies the change to one item and stamps the job finished once every item is.
    bool update(const std::string& job, std::size_t item,
                const std::function<void(PackageItem&)>& change);

    void expand(const std::string& job, std::size_t item, std::vector<PackageItem> into);

    // Cancels the queued items at once; returns the items that run now, for the caller to stop.
    [[nodiscard]] std::vector<std::size_t> cancel(const std::string& job,
                                                  std::optional<std::size_t> item);

    // After a restart, nothing runs: every unfinished item failed.
    [[nodiscard]] std::vector<std::string> recover();

    // Forgets the finished jobs beyond the newest kKeepFinished; returns their ids.
    [[nodiscard]] std::vector<std::string> prune();

    [[nodiscard]] nlohmann::json list(const std::optional<std::string>& job) const;

    [[nodiscard]] nlohmann::json save() const;
    void load(const nlohmann::json& j);

    [[nodiscard]] std::string new_id(const std::string& stamp) const;

private:
    void stamp_if_finished(PackageJob& job);
    void stamp(PackageItem& item);

    Clock now_;
    std::vector<PackageJob> jobs_;
};

}
