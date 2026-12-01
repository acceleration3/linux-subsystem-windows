#pragma once

#include "lsw/host/cli/output.hpp"

#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>
#include <memory>

namespace lsw::host::services::winget {
class WebFetcher;
}

namespace lsw::host::cli {

class GuestAccess;

struct OptionSpec {
    QString name;
    QString value;
    QString help;

    [[nodiscard]] bool takes_value() const { return !value.isEmpty(); }
};

struct CommandSpec {
    QString name;
    QString arguments;
    QString summary;
    QVector<OptionSpec> options;
    int min_args = 0;
    int max_args = -1;
};

// One parsed command line: `lsw-manager <area> <command words> [args] [--options]`.
struct Invocation {
    QString area;
    QString command;
    QStringList args;
    QHash<QString, QStringList> options;
    bool json = false;
    bool yes = false;
    bool no_start = false;

    [[nodiscard]] bool flag(const QString& name) const { return options.contains(name); }

    [[nodiscard]] QString value(const QString& name) const {
        const auto it = options.find(name);
        return it == options.end() || it->isEmpty() ? QString{} : it->last();
    }
};

struct Context {
    Output& out;
    GuestAccess& guest;
    QString config_dir;
    QString guest_user;
    // Where winget's catalog and the logos are kept (~/.cache/lsw), and how they are fetched:
    // null for the network.
    QString cache_dir;
    std::shared_ptr<services::winget::WebFetcher> web;
};

// An area of the manager on the command line (`pkg`, later others). It lists its commands for
// the parser and the help, and runs one parsed invocation.
class Area {
public:
    Area() = default;
    virtual ~Area() = default;
    Area(const Area&) = delete;
    Area& operator=(const Area&) = delete;

    [[nodiscard]] virtual QString name() const = 0;
    [[nodiscard]] virtual QString summary() const = 0;
    [[nodiscard]] virtual QVector<CommandSpec> commands() const = 0;

    [[nodiscard]] virtual ExitCode run(const Invocation& invocation, Context& context) = 0;
};

// How an area's invocation is carried out. In process for now; a client of the owning manager
// process can replace it without touching the areas.
class Runner {
public:
    Runner() = default;
    virtual ~Runner() = default;
    Runner(const Runner&) = delete;
    Runner& operator=(const Runner&) = delete;

    [[nodiscard]] virtual ExitCode run(Area& area, const Invocation& invocation,
                                       Context& context) = 0;
};

class InProcessRunner final : public Runner {
public:
    [[nodiscard]] ExitCode run(Area& area, const Invocation& invocation,
                               Context& context) override {
        return area.run(invocation, context);
    }
};

}  // namespace lsw::host::cli
