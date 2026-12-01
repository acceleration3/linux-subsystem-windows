#pragma once

#include "lsw/host/cli/area.hpp"

#include <QString>
#include <QStringList>
#include <cstdio>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace lsw::host::cli {

class GuestAccess;

// `lsw-manager <area> <command> [args] [--options]`. Areas register themselves; the parser,
// the global options (--json, --yes, --no-start, --help) and the help text are shared.
class CommandLine {
public:
    using AreaFactory = std::function<std::unique_ptr<Area>()>;

    CommandLine();
    ~CommandLine();
    CommandLine(CommandLine&&) noexcept;
    CommandLine& operator=(CommandLine&&) noexcept;
    CommandLine(const CommandLine&) = delete;
    CommandLine& operator=(const CommandLine&) = delete;

    void add(std::unique_ptr<Area> area);

    // The areas `lsw-manager` knows. Adding one here is all a new area needs.
    [[nodiscard]] static CommandLine standard();

    // Whether argv (with argv[0] the program, whatever its name) names an area.
    [[nodiscard]] bool handles(const QStringList& argv) const;

    struct Parsed {
        std::optional<Invocation> invocation;
        QString help;
        QString error;
        Area* area = nullptr;
    };

    [[nodiscard]] Parsed parse(const QStringList& argv) const;

    [[nodiscard]] ExitCode run(const QStringList& argv);

    struct Environment {
        GuestAccess& guest;
        std::FILE* out;
        std::FILE* err;
        QString config_dir;
        QString guest_user;
        QString cache_dir;
        std::shared_ptr<services::winget::WebFetcher> web;
    };

    [[nodiscard]] ExitCode run(const QStringList& argv, const Environment& environment);

    [[nodiscard]] QString help() const;
    [[nodiscard]] static QString area_help(const Area& area);
    [[nodiscard]] static QString command_help(const Area& area, const CommandSpec& spec);

    [[nodiscard]] static const QVector<OptionSpec>& global_options();

private:
    [[nodiscard]] Area* find(const QString& name) const;

    std::vector<std::unique_ptr<Area>> areas_;
};

}  // namespace lsw::host::cli
