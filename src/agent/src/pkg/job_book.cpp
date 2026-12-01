#include "lsw/agent/pkg/job_book.hpp"

#include <algorithm>
#include <stdexcept>

namespace lsw::agent::pkg {

namespace {

constexpr const char* kRestarted = "the agent restarted";

std::optional<std::string> optional_string(const nlohmann::json& j, const char* key) {
    const auto it = j.find(key);
    if (it == j.end() || it->is_null()) {
        return std::nullopt;
    }
    if (!it->is_string()) {
        throw std::invalid_argument(std::string{key} + " must be a string");
    }
    if (it->get<std::string>().empty()) {
        return std::nullopt;
    }
    return it->get<std::string>();
}

}

JobBook::JobBook(Clock now) : now_(std::move(now)) {}

std::vector<PackageOp> JobBook::parse_ops(const nlohmann::json& ops) {
    if (!ops.is_array() || ops.empty()) {
        throw std::invalid_argument("pkg_start: ops must be a non-empty list");
    }
    if (ops.size() > kMostOps) {
        throw std::invalid_argument("pkg_start: at most " + std::to_string(kMostOps) +
                                    " ops in one job");
    }
    std::vector<PackageOp> out;
    for (const auto& op : ops) {
        if (!op.is_object()) {
            throw std::invalid_argument("pkg_start: each op must be an object");
        }
        PackageOp parsed;
        const auto action = action_from_name(op.value("action", std::string{}));
        if (!action) {
            throw std::invalid_argument("pkg_start: action must be install, upgrade or uninstall");
        }
        parsed.action = *action;
        parsed.id = op.value("id", std::string{});
        if (parsed.id.empty()) {
            throw std::invalid_argument("pkg_start: an op has no id");
        }
        if (parsed.id == "*" && parsed.action != Action::Upgrade) {
            throw std::invalid_argument("pkg_start: id \"*\" is only for upgrade");
        }
        parsed.version = optional_string(op, "version");
        parsed.source = optional_string(op, "source");
        parsed.scope = optional_string(op, "scope");
        if (parsed.scope && *parsed.scope != "user" && *parsed.scope != "machine") {
            throw std::invalid_argument("pkg_start: an op's scope must be user or machine");
        }
        if (parsed.source && *parsed.source != "winget" && *parsed.source != "msstore") {
            throw std::invalid_argument("pkg_start: source must be winget or msstore");
        }
        out.push_back(std::move(parsed));
    }
    return out;
}

std::optional<std::string> JobBook::parse_scope(const nlohmann::json& params) {
    auto scope = optional_string(params, "scope");
    if (scope && *scope != "user" && *scope != "machine") {
        throw std::invalid_argument("scope must be user or machine");
    }
    return scope;
}

std::string JobBook::new_id(const std::string& stamp) const {
    for (int n = 1;; ++n) {
        std::string id = "pkg-" + stamp + "-" + std::to_string(n);
        if (find(id) == nullptr) {
            return id;
        }
    }
}

std::string JobBook::add(const std::vector<PackageOp>& ops, std::optional<std::string> scope,
                         bool interactive, std::string origin, const std::string& kind) {
    if (origin != "manager" && origin != "cli") {
        throw std::invalid_argument("origin must be manager or cli");
    }
    if (ops.empty()) {
        throw std::invalid_argument("a job needs at least one op");
    }
    PackageJob job;
    const std::string started = now_();
    std::string stamp;
    for (const char c : started) {
        if (c >= '0' && c <= '9') {
            stamp.push_back(c);
        }
        if (stamp.size() == 8 && c == 'T') {
            stamp.push_back('-');
        }
    }
    stamp = stamp.substr(0, 15);
    job.job = new_id(stamp);
    job.origin = std::move(origin);
    job.scope = std::move(scope);
    job.interactive = interactive;
    job.started_at = started;
    for (const auto& op : ops) {
        PackageItem item;
        item.id = op.id;
        item.name = op.id;
        item.action = op.action;
        item.version = op.version;
        item.source = op.source;
        item.scope = op.scope;
        item.kind = kind;
        job.items.push_back(std::move(item));
    }
    jobs_.push_back(std::move(job));
    return jobs_.back().job;
}

const PackageJob* JobBook::find(const std::string& job) const {
    const auto it = std::find_if(jobs_.begin(), jobs_.end(),
                                 [&](const PackageJob& j) { return j.job == job; });
    return it == jobs_.end() ? nullptr : &*it;
}

PackageJob* JobBook::find(const std::string& job) {
    const auto it = std::find_if(jobs_.begin(), jobs_.end(),
                                 [&](const PackageJob& j) { return j.job == job; });
    return it == jobs_.end() ? nullptr : &*it;
}

std::optional<std::pair<std::string, std::size_t>> JobBook::next_item() const {
    for (const auto& job : jobs_) {
        for (std::size_t i = 0; i < job.items.size(); ++i) {
            if (job.items[i].state == ItemState::Queued) {
                return std::make_pair(job.job, i);
            }
        }
    }
    return std::nullopt;
}

void JobBook::stamp(PackageItem& item) {
    if (item.state != ItemState::Queued && !finished(item.state) && !item.started_at) {
        item.started_at = now_();
    }
    if (finished(item.state) && !item.finished_at) {
        item.finished_at = now_();
    }
    if (item.state != ItemState::Downloading) {
        item.bytes_per_second.reset();
    }
}

void JobBook::stamp_if_finished(PackageJob& job) {
    if (job.done() && !job.finished_at) {
        job.finished_at = now_();
    }
}

bool JobBook::update(const std::string& job, std::size_t item,
                     const std::function<void(PackageItem&)>& change) {
    PackageJob* j = find(job);
    if (j == nullptr || item >= j->items.size()) {
        return false;
    }
    PackageItem& target = j->items[item];
    if (finished(target.state)) {
        return false;
    }
    change(target);
    stamp(target);
    stamp_if_finished(*j);
    return true;
}

void JobBook::expand(const std::string& job, std::size_t item, std::vector<PackageItem> into) {
    PackageJob* j = find(job);
    if (j == nullptr || item >= j->items.size()) {
        return;
    }
    const auto at = j->items.begin() + static_cast<std::ptrdiff_t>(item);
    j->items.erase(at);
    j->items.insert(j->items.begin() + static_cast<std::ptrdiff_t>(item),
                    std::make_move_iterator(into.begin()), std::make_move_iterator(into.end()));
    stamp_if_finished(*j);
}

std::vector<std::size_t> JobBook::cancel(const std::string& job, std::optional<std::size_t> item) {
    PackageJob* j = find(job);
    if (j == nullptr) {
        throw std::invalid_argument("pkg_cancel: no job " + job);
    }
    if (item && *item >= j->items.size()) {
        throw std::invalid_argument("pkg_cancel: job " + job + " has no item " +
                                    std::to_string(*item));
    }
    std::vector<std::size_t> running;
    for (std::size_t i = 0; i < j->items.size(); ++i) {
        if (item && *item != i) {
            continue;
        }
        PackageItem& it = j->items[i];
        if (it.state == ItemState::Queued) {
            it.state = ItemState::Cancelled;
            it.message = "cancelled before it started";
            it.reason = reason::kCancelled;
            stamp(it);
        } else if (!finished(it.state)) {
            running.push_back(i);
        }
    }
    stamp_if_finished(*j);
    return running;
}

std::vector<std::string> JobBook::recover() {
    std::vector<std::string> changed;
    for (auto& job : jobs_) {
        bool touched = false;
        for (auto& item : job.items) {
            if (!finished(item.state)) {
                item.state = ItemState::Failed;
                item.message = kRestarted;
                item.reason = reason::kAgentRestarted;
                stamp(item);
                touched = true;
            }
        }
        if (touched) {
            stamp_if_finished(job);
            changed.push_back(job.job);
        }
    }
    return changed;
}

std::vector<std::string> JobBook::prune() {
    std::vector<std::string> removed;
    std::size_t finished_seen = 0;
    for (auto it = jobs_.rbegin(); it != jobs_.rend(); ++it) {
        if (it->done() && ++finished_seen > kKeepFinished) {
            removed.push_back(it->job);
        }
    }
    jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(),
                               [&](const PackageJob& j) {
                                   return std::find(removed.begin(), removed.end(), j.job) !=
                                          removed.end();
                               }),
                jobs_.end());
    return removed;
}

nlohmann::json JobBook::list(const std::optional<std::string>& job) const {
    nlohmann::json out = nlohmann::json::array();
    if (job) {
        if (const auto* j = find(*job)) {
            out.push_back(j->to_json());
            return out;
        }
        throw std::invalid_argument("pkg_jobs: no job " + *job);
    }
    std::size_t finished_seen = 0;
    std::vector<const PackageJob*> shown;
    for (auto it = jobs_.rbegin(); it != jobs_.rend(); ++it) {
        if (!it->done() || ++finished_seen <= kKeepFinished) {
            shown.push_back(&*it);
        }
    }
    for (auto it = shown.rbegin(); it != shown.rend(); ++it) {
        out.push_back((*it)->to_json());
    }
    return out;
}

nlohmann::json JobBook::save() const {
    nlohmann::json list = nlohmann::json::array();
    for (const auto& job : jobs_) {
        list.push_back(job.to_disk());
    }
    return {{"version", 1}, {"jobs", std::move(list)}};
}

void JobBook::load(const nlohmann::json& j) {
    jobs_.clear();
    const auto it = j.find("jobs");
    if (it == j.end() || !it->is_array()) {
        return;
    }
    for (const auto& job : *it) {
        if (!job.is_object()) {
            continue;
        }
        try {
            PackageJob parsed = PackageJob::from_json(job);
            if (!parsed.job.empty() && find(parsed.job) == nullptr) {
                jobs_.push_back(std::move(parsed));
            }
        } catch (const nlohmann::json::exception&) {
            continue;
        }
    }
}

}
