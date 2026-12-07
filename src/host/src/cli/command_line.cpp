#include "lsw/host/cli/command_line.hpp"

#include "lsw/host/cli/auto_area.hpp"
#include "lsw/host/cli/guest_access.hpp"
#include "lsw/host/cli/pkg_area.hpp"

#include <algorithm>
#include <utility>

namespace lsw::host::cli {

namespace {

constexpr QLatin1StringView kProgram{"lsw"};

bool is_option(const QString& token) {
    return token.startsWith(QLatin1Char('-')) && token.size() > 1;
}

QString option_label(const OptionSpec& option) {
    QString label = QStringLiteral("--") + option.name;
    if (option.takes_value()) {
        label += QLatin1Char(' ') + option.value;
    }
    return label;
}

QString columns(const QVector<QPair<QString, QString>>& rows) {
    qsizetype width = 0;
    for (const auto& row : rows) {
        width = std::max(width, row.first.size());
    }
    QString out;
    for (const auto& row : rows) {
        out += QStringLiteral("  ") + row.first.leftJustified(width + 3) + row.second +
               QLatin1Char('\n');
    }
    return out;
}

constexpr QLatin1StringView kExitCodes{
    "Exit codes: 0 done, 1 something failed (the rest still ran), 2 bad arguments,\n"
    "3 nothing matched, 4 Windows is off, unreachable or too old.\n"};

}  // namespace

CommandLine::CommandLine() = default;
CommandLine::~CommandLine() = default;
CommandLine::CommandLine(CommandLine&&) noexcept = default;
CommandLine& CommandLine::operator=(CommandLine&&) noexcept = default;

void CommandLine::add(std::unique_ptr<Area> area) {
    areas_.push_back(std::move(area));
}

CommandLine CommandLine::standard() {
    CommandLine line;
    line.add(std::make_unique<PkgArea>());
    line.add(std::make_unique<AutoArea>());
    return line;
}

const QVector<OptionSpec>& CommandLine::global_options() {
    static const QVector<OptionSpec> options{
        {QStringLiteral("json"),
         {},
         QStringLiteral("One JSON document on stdout; progress goes to stderr.")},
        {QStringLiteral("yes"),
         {},
         QStringLiteral("No questions: answers yes to every confirmation.")},
        {QStringLiteral("no-start"),
         {},
         QStringLiteral("Fail with exit code 4 instead of starting Windows when it is off.")},
        {QStringLiteral("help"), {}, QStringLiteral("This help.")},
    };
    return options;
}

Area* CommandLine::find(const QString& name) const {
    for (const auto& area : areas_) {
        if (area->name() == name) {
            return area.get();
        }
    }
    return nullptr;
}

bool CommandLine::handles(const QStringList& argv) const {
    return argv.size() >= 2 && find(argv[1]) != nullptr;
}

QString CommandLine::help() const {
    QString out = QStringLiteral("Usage: %1 <area> <command> [arguments] [options]\n\nAreas:\n")
                      .arg(kProgram);
    QVector<QPair<QString, QString>> rows;
    for (const auto& area : areas_) {
        rows.push_back({area->name(), area->summary()});
    }
    out += columns(rows);
    out += QStringLiteral("\n%1 <area> --help lists an area's commands.\n").arg(kProgram);
    return out;
}

QString CommandLine::area_help(const Area& area) {
    QString out = QStringLiteral("%1 %2: %3\n\nUsage: %1 %2 <command> [arguments] [options]\n\n"
                                 "Commands:\n")
                      .arg(kProgram, area.name(), area.summary());
    QVector<QPair<QString, QString>> rows;
    for (const auto& spec : area.commands()) {
        rows.push_back({(spec.name + QLatin1Char(' ') + spec.arguments).trimmed(), spec.summary});
    }
    out += columns(rows);
    out += QStringLiteral("\nOn every command:\n");
    rows.clear();
    for (const auto& option : global_options()) {
        rows.push_back({option_label(option), option.help});
    }
    out += columns(rows);
    out += QStringLiteral("\n%1 %2 <command> --help shows a command's options.\n")
               .arg(kProgram, area.name());
    return out + kExitCodes;
}

QString CommandLine::command_help(const Area& area, const CommandSpec& spec) {
    QString out = QStringLiteral("Usage: %1 %2 %3 %4\n\n%5\n")
                      .arg(kProgram, area.name(), spec.name, spec.arguments, spec.summary);
    if (!spec.options.isEmpty()) {
        out += QStringLiteral("\nOptions:\n");
        QVector<QPair<QString, QString>> rows;
        for (const auto& option : spec.options) {
            rows.push_back({option_label(option), option.help});
        }
        out += columns(rows);
    }
    out += QStringLiteral("\nAlso --json, --yes, --no-start and --help.\n");
    return out + kExitCodes;
}

CommandLine::Parsed CommandLine::parse(const QStringList& argv) const {
    Parsed parsed;
    if (argv.size() < 2) {
        parsed.help = help();
        return parsed;
    }
    Area* area = find(argv[1]);
    if (area == nullptr) {
        parsed.error = QStringLiteral("no area is named %1").arg(argv[1]);
        return parsed;
    }
    parsed.area = area;
    Invocation invocation;
    invocation.area = area->name();
    QStringList rest = argv.mid(2);

    bool wants_help = false;
    QStringList words;
    while (!rest.isEmpty()) {
        const QString& token = rest.first();
        if (token == QLatin1String("--json")) {
            invocation.json = true;
        } else if (token == QLatin1String("--yes") || token == QLatin1String("-y")) {
            invocation.yes = true;
        } else if (token == QLatin1String("--no-start")) {
            invocation.no_start = true;
        } else if (token == QLatin1String("--help") || token == QLatin1String("-h")) {
            wants_help = true;
        } else {
            break;
        }
        rest.removeFirst();
    }
    for (const auto& token : rest) {
        if (is_option(token)) {
            break;
        }
        words << token;
    }

    const auto specs = area->commands();
    const CommandSpec* spec = nullptr;
    int used = 0;
    for (const auto& candidate : specs) {
        const QStringList name = candidate.name.split(QLatin1Char(' '));
        if (name.size() > words.size() || name.size() <= used) {
            continue;
        }
        if (std::equal(name.begin(), name.end(), words.begin())) {
            spec = &candidate;
            used = static_cast<int>(name.size());
        }
    }
    if (spec == nullptr) {
        if (words.isEmpty() || words.first() == QLatin1String("help")) {
            parsed.help = area_help(*area);
            return parsed;
        }
        const QString& prefix = words.first();
        const bool group = std::any_of(specs.begin(), specs.end(), [&](const CommandSpec& s) {
            return s.name.startsWith(prefix + QLatin1Char(' '));
        });
        if (group && !wants_help) {
            parsed.error = QStringLiteral("%1 %2 needs a command; %3 %1 --help lists them")
                               .arg(area->name(), prefix, kProgram);
        } else if (wants_help && group) {
            parsed.help = area_help(*area);
        } else {
            parsed.error = QStringLiteral("%1 has no command %2; %3 %1 --help lists them")
                               .arg(area->name(), prefix, kProgram);
        }
        return parsed;
    }
    invocation.command = spec->name;
    rest = rest.mid(used);

    bool options_done = false;
    for (int i = 0; i < rest.size(); ++i) {
        const QString& token = rest[i];
        if (options_done || !is_option(token)) {
            invocation.args << token;
            continue;
        }
        if (token == QLatin1String("--")) {
            options_done = true;
            continue;
        }
        if (token == QLatin1String("--json")) {
            invocation.json = true;
            continue;
        }
        if (token == QLatin1String("--yes") || token == QLatin1String("-y")) {
            invocation.yes = true;
            continue;
        }
        if (token == QLatin1String("--no-start")) {
            invocation.no_start = true;
            continue;
        }
        if (token == QLatin1String("--help") || token == QLatin1String("-h")) {
            wants_help = true;
            continue;
        }
        QString name = token.mid(2);
        QString value;
        bool inline_value = false;
        if (const qsizetype eq = name.indexOf(QLatin1Char('=')); eq >= 0) {
            value = name.mid(eq + 1);
            name.truncate(eq);
            inline_value = true;
        }
        const auto option = std::find_if(spec->options.begin(), spec->options.end(),
                                         [&](const OptionSpec& o) { return o.name == name; });
        if (!token.startsWith(QLatin1String("--")) || option == spec->options.end()) {
            parsed.error =
                QStringLiteral("%1 %2 takes no option %3").arg(area->name(), spec->name, token);
            return parsed;
        }
        if (option->takes_value() && !inline_value) {
            if (i + 1 >= rest.size()) {
                parsed.error = QStringLiteral("--%1 needs %2").arg(name, option->value);
                return parsed;
            }
            value = rest[++i];
        } else if (!option->takes_value() && inline_value) {
            parsed.error = QStringLiteral("--%1 takes no value").arg(name);
            return parsed;
        }
        invocation.options[name] << value;
    }
    if (wants_help) {
        parsed.help = command_help(*area, *spec);
        return parsed;
    }
    const auto count = invocation.args.size();
    if (count < spec->min_args || (spec->max_args >= 0 && count > spec->max_args)) {
        parsed.error = QStringLiteral("usage: %1 %2 %3 %4")
                           .arg(kProgram, area->name(), spec->name, spec->arguments);
        return parsed;
    }
    parsed.invocation = std::move(invocation);
    return parsed;
}

ExitCode CommandLine::run(const QStringList& argv) {
    LocalGuestAccess guest;
    return run(argv, {guest, stdout, stderr, guest.config_dir(), guest.guest_user(),
                      guest.cache_dir(), nullptr});
}

ExitCode CommandLine::run(const QStringList& argv, const Environment& environment) {
    const Parsed parsed = parse(argv);
    if (!parsed.help.isEmpty()) {
        (void)std::fputs(parsed.help.toUtf8().constData(), environment.out);
        (void)std::fflush(environment.out);
        return ExitCode::Done;
    }
    if (!parsed.invocation) {
        Output out(environment.out, environment.err, false);
        out.error(parsed.error);
        return ExitCode::Usage;
    }
    Output out(environment.out, environment.err, parsed.invocation->json);
    Context context{out,
                    environment.guest,
                    environment.config_dir,
                    environment.guest_user,
                    environment.cache_dir,
                    environment.web};
    InProcessRunner runner;
    return runner.run(*parsed.area, *parsed.invocation, context);
}

}  // namespace lsw::host::cli
