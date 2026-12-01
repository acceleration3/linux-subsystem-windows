#pragma once

#include "lsw/host/cli/area.hpp"

#include <functional>
#include <memory>

namespace lsw::host::services {
class PackagesService;
}

namespace lsw::host::cli {

// `lsw pkg`: a front end over PackagesService, the same calls the Packages page and the MCP
// tools make.
//
// clang-format off
// Parity: manager action | CLI command | MCP tool
//   Discover: search the catalog           | pkg search <q> [--category C]        | pkg_search
//   Discover: Search all of winget         | pkg search <q> --all                 | pkg_search all
//   Discover: Search the Microsoft Store   | pkg search <q> --all --source msstore | pkg_search source
//   Browse: a category, tag, A–Z, sort, page | pkg browse [<cat>] [--tag --letter --sort --page] | pkg_browse
//   Browse: a publisher                    | pkg browse --publisher P             | pkg_browse publisher
//   Browse: the category chips             | pkg categories                       | pkg_categories
//   Browse: Publishers                     | pkg publishers [<filter>]            | pkg_publishers
//   Browse: the tag chips                  | pkg tags [<category>]                | pkg_tags
//   A card's or a details page's logo      | pkg logo <id> [<file>]               | pkg_logo
//   Browse: the logos switch               | pkg logos [on|off]                   | pkg_logos
//   Details (Show all versions)            | pkg show <id> [--versions]           | pkg_show
//   Queue: Install (Install n, update m)   | pkg install <id>[@v]... [--scope machine] [--interactive] | pkg_install
//   Details: Install <version>             | pkg install <id>@<version>           | pkg_install
//   Installed: Update, Update n selected   | pkg upgrade <id>...                  | pkg_upgrade
//   Installed: Update all n                | pkg upgrade --all                    | pkg_upgrade all
//   Installed: Uninstall                   | pkg uninstall <id>...                | pkg_uninstall
//   Installed: Pin, Details: Keep version  | pkg pin <id> [--version V]           | pkg_pin
//   Installed: Unpin                       | pkg unpin <id>                       | pkg_pin remove
//   Installed: All/Updates/Pinned/Not from winget, Check again
//                                          | pkg list [--all|--upgradable|--pinned] | pkg_list shown
//   Activity: jobs and their progress      | pkg jobs [<job>] [--follow]          | pkg_jobs
//   Activity: the live log                 | pkg log <job> [<item>] [--follow]    | pkg_job_log
//   Activity: Cancel the rest, remove one  | pkg cancel <job> [<item>]            | pkg_cancel
//   Activity: Retry, Retry as <user>       | pkg retry <job> [<item>...] [--scope user] | pkg_retry
//   Header: refresh the sources and index  | pkg sources --refresh                | pkg_status refresh, pkg_catalog refresh
//   winget missing: Install App Installer  | pkg bootstrap                        | pkg_bootstrap
//   Header and status line                 | pkg status                           | pkg_status
//   Packs: the cards, View                 | pkg pack list, pkg pack show <name>  | pkg_packs
//   Packs: Install n                       | pkg pack apply <name>                | pkg_pack_apply
//   Packs: Export                          | pkg pack export <name> [<file>]      | -
//   Installed: Export as pack              | pkg pack export --installed <name>   | -
//   Queue: Save as pack; New pack          | pkg pack new <name> [<id>...]        | -
//   Packs: Edit (add, remove, rename, describe) | pkg pack add|remove|rename|describe | -
//   Packs: Delete                          | pkg pack delete <name>               | -
//   Packs: Import a pack                   | pkg pack import <file>               | -
// clang-format on
class PkgArea final : public Area {
public:
    using ServiceFactory =
        std::function<std::unique_ptr<services::PackagesService>(Context& context)>;

    PkgArea();
    explicit PkgArea(ServiceFactory factory);
    ~PkgArea() override;

    [[nodiscard]] QString name() const override;
    [[nodiscard]] QString summary() const override;
    [[nodiscard]] QVector<CommandSpec> commands() const override;

    [[nodiscard]] ExitCode run(const Invocation& invocation, Context& context) override;

private:
    ServiceFactory factory_;
};

}  // namespace lsw::host::cli
