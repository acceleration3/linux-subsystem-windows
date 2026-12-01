#include "lsw/agent/pkg/winget_api.hpp"

#include "lsw/agent/pkg/winget_table.hpp"

#include <nlohmann/json.hpp>

#include <charconv>
#include <cstdio>
#include <utility>

namespace lsw::agent::pkg {

namespace {

using nlohmann::json;

constexpr std::uint32_t kInternalError = 0x8A150001U;
constexpr std::uint32_t kNotFound = 0x8A150014U;

std::string text(const json& j, const char* key) {
    const auto it = j.find(key);
    return it != j.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

bool flag(const json& j, const char* key) {
    const auto it = j.find(key);
    return it != j.end() && it->is_boolean() && it->get<bool>();
}

std::vector<std::string> strings(const json& j, const char* key) {
    std::vector<std::string> out;
    const auto it = j.find(key);
    if (it == j.end() || !it->is_array()) {
        return out;
    }
    for (const auto& v : *it) {
        if (v.is_string()) {
            out.push_back(v.get<std::string>());
        }
    }
    return out;
}

std::optional<std::uint64_t> count(const json& j, const char* key) {
    const auto it = j.find(key);
    if (it == j.end() || !it->is_number_unsigned()) {
        if (it != j.end() && it->is_number_integer() && it->get<long long>() >= 0) {
            return static_cast<std::uint64_t>(it->get<long long>());
        }
        return std::nullopt;
    }
    return it->get<std::uint64_t>();
}

std::string megabytes(std::uint64_t bytes) {
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
    return buffer;
}

ApiPackage package_of(const json& j) {
    ApiPackage p;
    p.id = text(j, "id");
    p.name = text(j, "name");
    p.source = text(j, "source");
    p.installed_version = text(j, "installed_version");
    p.latest_version = text(j, "latest_version");
    p.scope = text(j, "scope");
    p.publisher = text(j, "publisher");
    p.installer_type = text(j, "installer_type");
    p.match = text(j, "match");
    p.description = text(j, "description");
    p.license = text(j, "license");
    p.license_url = text(j, "license_url");
    p.homepage = text(j, "homepage");
    p.release_notes_url = text(j, "release_notes_url");
    p.versions = strings(j, "versions");
    p.tags = strings(j, "tags");
    p.scopes = strings(j, "scopes");
    p.architectures = strings(j, "architectures");
    p.installed = flag(j, "installed");
    p.update_available = flag(j, "update_available");
    p.detailed = j.contains("scopes");
    return p;
}

}

std::optional<std::int32_t> WingetApi::parse_hex(std::string_view s) {
    if (s.size() > 2 && s[0] == '0' && (s[1] == 'x' || s[1] == 'X')) {
        s.remove_prefix(2);
    }
    std::uint32_t value = 0;
    const auto [ptr, ec] = std::from_chars(s.data(), s.data() + s.size(), value, 16);
    if (s.empty() || ec != std::errc{} || ptr != s.data() + s.size()) {
        return std::nullopt;
    }
    return static_cast<std::int32_t>(value);
}

void WingetApiReader::feed(std::string_view bytes) {
    pending_.append(bytes);
    for (auto eol = pending_.find('\n'); eol != std::string::npos; eol = pending_.find('\n')) {
        std::string one = pending_.substr(0, eol);
        pending_.erase(0, eol + 1);
        line(one);
    }
}

void WingetApiReader::finish() {
    if (!pending_.empty()) {
        std::string rest = std::move(pending_);
        pending_.clear();
        line(rest);
    }
}

std::string WingetApiReader::take_log() {
    return std::exchange(log_, {});
}

void WingetApiReader::line(std::string_view raw) {
    while (!raw.empty() && (raw.back() == '\r' || raw.back() == ' ')) {
        raw.remove_suffix(1);
    }
    if (raw.empty()) {
        return;
    }
    const json j = json::parse(raw, nullptr, false);
    if (j.is_discarded() || !j.is_object()) {
        log_ += std::string{raw} + "\n";
        return;
    }
    const std::string type = text(j, "type");
    if (type == "hello") {
        hello_ = true;
        api_version_ = text(j, "version");
        log_ += "winget COM API " + (api_version_.empty() ? std::string{"(no version)"} : api_version_) + "\n";
    } else if (type == "package") {
        packages_.push_back(package_of(j));
    } else if (type == "progress") {
        ApiProgress p;
        p.op = text(j, "op");
        p.state = text(j, "state");
        p.bytes = count(j, "bytes_downloaded");
        p.total = count(j, "bytes_required");
        any_progress_ = true;
        if (p.state != last_state_) {
            last_state_ = p.state;
            std::string note = p.state;
            if (p.total && *p.total > 0) {
                note += " (" + megabytes(p.bytes.value_or(0)) + " of " + megabytes(*p.total) + ")";
            }
            log_ += note + "\n";
        }
        if (on_progress_) {
            on_progress_(p);
        }
    } else if (type == "result") {
        ApiResult r;
        r.op = text(j, "op");
        r.status = text(j, "status");
        r.ok = flag(j, "ok");
        r.reboot_required = flag(j, "reboot_required");
        r.version = text(j, "version");
        if (const auto it = j.find("status_code"); it != j.end() && it->is_number_integer()) {
            r.status_code = it->get<int>();
        }
        r.extended_error = WingetApi::parse_hex(text(j, "extended_error"));
        if (const auto it = j.find("installer_error"); it != j.end() && it->is_number_integer()) {
            r.installer_error = it->get<std::int64_t>();
        }
        std::string note = "result: " + r.status;
        if (r.extended_error) {
            note += ", " + WingetExit::hex(*r.extended_error);
        }
        if (r.installer_error) {
            note += ", installer exit code " + std::to_string(*r.installer_error);
        }
        if (r.reboot_required) {
            note += ", Windows needs a restart";
        }
        log_ += note + "\n";
        result_ = std::move(r);
    } else if (type == "error") {
        ApiError e;
        e.stage = text(j, "stage");
        e.hresult = WingetApi::parse_hex(text(j, "hresult"));
        e.message = text(j, "message");
        log_ += "error (" + e.stage + ")" + (e.hresult ? " " + WingetExit::hex(*e.hresult) : std::string{}) +
                ": " + e.message + "\n";
        error_ = std::move(e);
    } else if (type == "done") {
        done_ = true;
    }
}

WingetApi::Route WingetApi::route(const PackageItem& item, const std::optional<std::string>& scope,
                                  bool metadata_present, bool pinned) {
    if (item.kind != "winget") {
        return {false, "not a winget item"};
    }
    if (item.id == "*") {
        return {false, "upgrade everything is expanded first"};
    }
    if (scope != std::optional<std::string>{"user"}) {
        return {false, scope ? "machine scope runs elevated" : "the default scope runs elevated"};
    }
    if (!metadata_present) {
        return {false, "Microsoft.Management.Deployment.winmd is not next to the agent"};
    }
    if (pinned && item.action != Action::Uninstall) {
        return {false, "the package is pinned, and only winget.exe honours pins"};
    }
    return {true, {}};
}

std::vector<std::string> WingetApi::item_args(const PackageItem& item, const std::optional<std::string>& scope,
                                              bool interactive) {
    std::vector<std::string> args{std::string{action_name(item.action)}, "--id", item.id};
    if (item.version) {
        args.insert(args.end(), {"--version", *item.version});
    }
    if (item.source) {
        args.insert(args.end(), {"--source", *item.source});
    }
    if (scope) {
        args.insert(args.end(), {"--scope", *scope});
    }
    if (interactive) {
        args.emplace_back("--interactive");
    }
    args.emplace_back("--cancel-on-stdin");
    return args;
}

std::vector<std::string> WingetApi::search_args(std::string_view query, const std::optional<std::string>& source,
                                                bool exact, int count) {
    std::vector<std::string> args{"find", "--query", std::string{query}, "--limit", std::to_string(count)};
    if (exact) {
        args.emplace_back("--exact");
    }
    if (source) {
        args.insert(args.end(), {"--source", *source});
    }
    return args;
}

std::vector<std::string> WingetApi::show_args(std::string_view id, const std::optional<std::string>& source,
                                              bool versions) {
    std::vector<std::string> args{"show", "--id", std::string{id}};
    if (source) {
        args.insert(args.end(), {"--source", *source});
    }
    if (versions) {
        args.emplace_back("--versions");
    }
    return args;
}

std::vector<std::string> WingetApi::list_args(bool upgrades_only) {
    std::vector<std::string> args{"list"};
    if (upgrades_only) {
        args.emplace_back("--upgrades");
    }
    return args;
}

std::vector<std::string> WingetApi::list_id_args(std::string_view id, const std::optional<std::string>& scope) {
    std::vector<std::string> args{"list", "--id", std::string{id}};
    if (scope) {
        args.insert(args.end(), {"--scope", *scope});
    }
    return args;
}

std::optional<std::string> WingetApi::run_scope(const std::optional<std::string>& job_scope, const PackageItem& item,
                                                const std::function<std::optional<std::string>()>& installed) {
    if (job_scope) {
        return job_scope;
    }
    if (item.scope) {
        return item.scope;
    }
    if (item.kind != "winget" || item.id == "*" || item.action == Action::Install || !installed) {
        return std::nullopt;
    }
    auto found = installed();
    if (found && *found != "user" && *found != "machine") {
        return std::nullopt;
    }
    return found;
}

std::optional<std::string> WingetApi::installed_scope(const std::vector<ApiPackage>& listed, std::string_view id,
                                                      const std::optional<std::string>& listed_as) {
    for (const auto& p : listed) {
        if (!WingetTable::iequals(p.id, id)) {
            continue;
        }
        if (p.scope == "user" || p.scope == "machine") {
            return p.scope;
        }
        if (listed_as) {
            return listed_as;
        }
    }
    return std::nullopt;
}

bool WingetApi::item_falls_back(bool ran, int exit_code, const WingetApiReader& reader) {
    if (!ran || exit_code == kUsage || exit_code == kUnavailable) {
        return true;
    }
    if (exit_code == kDone || exit_code == kCancelled || reader.result() || reader.any_progress()) {
        return false;
    }
    // Stopped before the operation started: winget.exe answers a missing package the same way,
    // anything else it may well do.
    const auto& e = reader.error();
    return !(e && e->stage == "find");
}

bool WingetApi::read_falls_back(bool ran, int exit_code, const WingetApiReader& reader) {
    return !ran || exit_code != kDone || !reader.done();
}

std::optional<std::uint32_t> WingetApi::status_code(std::string_view status, Action action) {
    struct Code {
        std::string_view status;
        std::uint32_t code;
    };
    static constexpr Code kCommon[] = {
        {"blocked_by_policy", 0x8A15003AU}, {"catalog_error", 0x8A15004BU}, {"internal_error", kInternalError},
        {"invalid_options", 0x8A150002U},   {"manifest_error", 0x8A15002AU},
    };
    static constexpr Code kInstall[] = {
        {"download_error", 0x8A150008U},
        {"no_applicable_installers", 0x8A150010U},
        {"no_applicable_upgrade", 0x8A15002BU},
        {"package_agreements_not_accepted", 0x8A150041U},
    };
    static constexpr Code kUninstall[] = {{"uninstall_error", 0x8A150030U}};
    for (const auto& c : kCommon) {
        if (c.status == status) {
            return c.code;
        }
    }
    if (action == Action::Uninstall) {
        for (const auto& c : kUninstall) {
            if (c.status == status) {
                return c.code;
            }
        }
    } else {
        for (const auto& c : kInstall) {
            if (c.status == status) {
                return c.code;
            }
        }
    }
    return std::nullopt;
}

int WingetApi::exit_code_of(const ApiResult& r, Action action) {
    if (r.ok) {
        return 0;
    }
    // winget.exe says "no applicable update" (0x8A15002B) for an upgrade of what is current; the
    // API reports the same with the extended error 0x8A15004F (not newer than installed).
    if (r.status == "no_applicable_upgrade" && action != Action::Uninstall) {
        return static_cast<int>(0x8A15002BU);
    }
    if (r.extended_error && *r.extended_error != 0) {
        return *r.extended_error;
    }
    if (r.installer_error && *r.installer_error != 0 &&
        (r.status == "install_error" || r.status == "uninstall_error")) {
        return static_cast<int>(*r.installer_error);
    }
    if (const auto code = status_code(r.status, action)) {
        return static_cast<int>(*code);
    }
    return static_cast<int>(kInternalError);
}

ExitVerdict WingetApi::verdict(int exit_code, const WingetApiReader& reader, Action action,
                               std::string_view account) {
    const auto& result = reader.result();
    if (exit_code == kCancelled || (result && result->status == "cancelled")) {
        ExitVerdict v;
        v.state = ItemState::Cancelled;
        v.message = "cancelled";
        v.reason = reason::kCancelled;
        return v;
    }
    if (result) {
        if (result->ok) {
            ExitVerdict v;
            v.state = ItemState::Done;
            if (result->reboot_required) {
                v.state = ItemState::RestartNeeded;
                v.message = "Windows needs a restart to finish";
                v.reason = reason::kRestartNeeded;
            }
            return v;
        }
        std::optional<int> installer;
        if (result->installer_error && *result->installer_error != 0) {
            installer = static_cast<int>(*result->installer_error);
        }
        ExitVerdict v = WingetExit::classify(exit_code_of(*result, action), {}, action, account, installer);
        if (result->reboot_required && v.state == ItemState::Done) {
            v.state = ItemState::RestartNeeded;
            v.message = "Windows needs a restart to finish";
            v.reason = reason::kRestartNeeded;
        }
        return v;
    }
    if (const auto& e = reader.error()) {
        const std::uint32_t code = e->hresult && *e->hresult != 0 ? static_cast<std::uint32_t>(*e->hresult)
                                                                  : kInternalError;
        ExitVerdict v = WingetExit::classify(static_cast<int>(code), {}, action, account, std::nullopt);
        if (v.state == ItemState::Done) {
            v.state = ItemState::Failed;
        }
        if (!WingetExit::describe(code) && !e->message.empty()) {
            v.message = e->message;
        }
        if (code == kNotFound) {
            v.reason = reason::kNotFound;
        }
        return v;
    }
    ExitVerdict v;
    v.state = ItemState::Failed;
    v.message = "winget's COM API ended with exit code " + std::to_string(exit_code) + " and no result";
    v.reason = reason::kWingetFailed;
    return v;
}

std::optional<ItemState> WingetApi::progress_state(const ApiProgress& p) {
    if (p.state == "downloading") {
        return ItemState::Downloading;
    }
    if (p.state == "installing" || p.state == "post_install" || p.state == "uninstalling" ||
        p.state == "post_uninstall" || p.state == "finished") {
        return ItemState::Installing;
    }
    return std::nullopt;
}

}
