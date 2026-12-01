#include "lsw/winget/records.hpp"

#include <nlohmann/json.hpp>

#include <array>
#include <cstdio>

namespace lsw::winget {

namespace {

using nlohmann::json;

template<std::size_t N>
std::string_view pick(const std::array<std::string_view, N>& names, int index) {
    if (index < 0 || static_cast<std::size_t>(index) >= N) {
        return "unknown";
    }
    return names[static_cast<std::size_t>(index)];
}

void put(json& j, const char* key, const std::string& value) {
    if (!value.empty()) {
        j[key] = value;
    }
}

std::string line(const json& j) {
    return j.dump(-1, ' ', false, json::error_handler_t::replace);
}

// Values of the InstallResultStatus, UninstallResultStatus, PackageInstallProgressState,
// PackageUninstallProgressState, ConnectResultStatus and FindPackagesResultStatus enums, in order.
constexpr std::array<std::string_view, 11> kInstallStatus{
    "ok",           "blocked_by_policy", "catalog_error",           "internal_error",
    "invalid_options", "download_error",  "install_error",           "manifest_error",
    "no_applicable_installers", "no_applicable_upgrade", "package_agreements_not_accepted",
};
constexpr std::array<std::string_view, 7> kUninstallStatus{
    "ok", "blocked_by_policy", "catalog_error", "internal_error", "invalid_options", "uninstall_error", "manifest_error",
};
constexpr std::array<std::string_view, 5> kInstallState{"queued", "downloading", "installing", "post_install",
                                                        "finished"};
constexpr std::array<std::string_view, 4> kUninstallState{"queued", "uninstalling", "post_uninstall", "finished"};
constexpr std::array<std::string_view, 3> kConnectStatus{"ok", "catalog_error", "source_agreements_not_accepted"};
// PackageMatchField and PackageInstallerType, in order; winget's own words for them.
constexpr std::array<std::string_view, 8> kMatchField{"", "id", "name", "moniker", "command", "tag",
                                                      "package_family_name", "product_code"};
constexpr std::array<std::string_view, 12> kInstallerType{"",    "inno",    "wix",     "msi",
                                                          "nullsoft", "zip", "msix",    "exe",
                                                          "burn",  "msstore", "portable", "font"};
constexpr std::array<std::string_view, 7> kFindStatus{"ok",          "blocked_by_policy", "catalog_error",
                                                      "internal_error", "invalid_options", "authentication_error",
                                                      "access_denied"};

}

std::string Records::hex(std::int32_t code) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "0x%08X", static_cast<unsigned>(code));
    return buf;
}

std::string_view Records::operation_name(Operation op) {
    switch (op) {
    case Operation::Upgrade:
        return "upgrade";
    case Operation::Uninstall:
        return "uninstall";
    case Operation::Install:
        break;
    }
    return "install";
}

std::string_view Records::install_status(int status) {
    return pick(kInstallStatus, status);
}

std::string_view Records::uninstall_status(int status) {
    return pick(kUninstallStatus, status);
}

std::string_view Records::install_state(int state) {
    return pick(kInstallState, state);
}

std::string_view Records::uninstall_state(int state) {
    return pick(kUninstallState, state);
}

std::string_view Records::connect_status(int status) {
    return pick(kConnectStatus, status);
}

std::string_view Records::find_status(int status) {
    return pick(kFindStatus, status);
}

std::string_view Records::installed_scope(std::string_view metadata) {
    // PackageVersionMetadataField::InstalledScope holds winget's manifest scope names.
    if (metadata == "User" || metadata == "user") {
        return "user";
    }
    if (metadata == "Machine" || metadata == "machine") {
        return "machine";
    }
    return "";
}

std::string_view Records::match_field(int field) {
    const auto name = pick(kMatchField, field);
    return name == "unknown" ? std::string_view{} : name;
}

std::string_view Records::installer_type(int type) {
    const auto name = pick(kInstallerType, type);
    return name == "unknown" ? std::string_view{} : name;
}

std::string Records::hello(std::string_view api_version, std::string_view server) {
    json j{{"type", "hello"}, {"api", "com"}};
    if (!api_version.empty()) {
        j["version"] = api_version;
    }
    if (!server.empty()) {
        j["server"] = server;
    }
    return line(j);
}

std::string Records::package(const PackageRecord& p) {
    json j{{"type", "package"}, {"id", p.id}, {"installed", p.installed}, {"update_available", p.update_available}};
    put(j, "name", p.name);
    put(j, "source", p.source);
    put(j, "installed_version", p.installed_version);
    put(j, "latest_version", p.latest_version);
    put(j, "scope", p.scope);
    put(j, "location", p.location);
    put(j, "publisher", p.publisher);
    put(j, "installer_type", p.installer_type);
    if (!p.versions.empty()) {
        j["versions"] = p.versions;
    }
    put(j, "match", p.match);
    if (p.detailed) {
        put(j, "description", p.description);
        put(j, "license", p.license);
        put(j, "license_url", p.license_url);
        put(j, "homepage", p.homepage);
        put(j, "release_notes_url", p.release_notes_url);
        j["tags"] = p.tags;
        j["scopes"] = p.scopes;
        j["architectures"] = p.architectures;
    }
    return line(j);
}

std::string Records::progress(const ProgressRecord& p) {
    json j{{"type", "progress"}, {"op", operation_name(p.op)}};
    if (p.op == Operation::Uninstall) {
        j["state"] = uninstall_state(p.state);
        j["install"] = p.install;
        return line(j);
    }
    j["state"] = install_state(p.state);
    j["bytes_downloaded"] = p.bytes_downloaded;
    j["bytes_required"] = p.bytes_required;
    j["download"] = p.download;
    j["install"] = p.install;
    return line(j);
}

std::string Records::result(const ResultRecord& r) {
    const auto status = r.op == Operation::Uninstall ? uninstall_status(r.status) : install_status(r.status);
    json j{{"type", "result"},
           {"op", operation_name(r.op)},
           {"id", r.id},
           {"ok", r.ok()},
           {"status", r.cancelled           ? std::string_view{"cancelled"}
                      : r.already_installed ? std::string_view{"already_installed"}
                                            : status},
           {"status_code", r.status},
           {"reboot_required", r.reboot_required}};
    put(j, "version", r.version);
    if (r.extended_error != 0) {
        j["extended_error"] = hex(r.extended_error);
    }
    if (r.installer_error != 0) {
        j["installer_error"] = r.installer_error;
    }
    return line(j);
}

std::string Records::done(std::size_t count, bool truncated) {
    return line(json{{"type", "done"}, {"count", count}, {"truncated", truncated}});
}

std::string Records::error(std::string_view stage, std::int32_t hresult, std::string_view message) {
    json j{{"type", "error"}, {"stage", stage}};
    if (hresult != 0) {
        j["hresult"] = hex(hresult);
    }
    if (!message.empty()) {
        j["message"] = message;
    }
    return line(j);
}

bool ProgressThrottle::admit(const ProgressRecord& p, Clock::time_point now) {
    const bool first = !any_;
    const bool state_changed = first || p.state != previous_.state || p.op != previous_.op;
    const bool moved = p.bytes_downloaded != previous_.bytes_downloaded ||
                       p.bytes_required != previous_.bytes_required || p.download != previous_.download ||
                       p.install != previous_.install;
    const bool due = now - last_ >= interval_;
    if (!state_changed && !(moved && due)) {
        return false;
    }
    any_ = true;
    last_ = now;
    previous_ = p;
    return true;
}

}
