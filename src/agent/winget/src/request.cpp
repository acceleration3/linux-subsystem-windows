#include "lsw/winget/request.hpp"

#include <charconv>
#include <optional>

namespace lsw::winget {

namespace {

struct VerbName {
    std::string_view name;
    Verb verb;
};

constexpr VerbName kVerbs[] = {
    {"probe", Verb::Probe},         {"find", Verb::Find},       {"show", Verb::Show},
    {"list", Verb::List},
    {"install", Verb::Install},     {"upgrade", Verb::Upgrade}, {"uninstall", Verb::Uninstall},
};

std::optional<Verb> verb_of(std::string_view name) {
    for (const auto& v : kVerbs) {
        if (v.name == name) {
            return v.verb;
        }
    }
    return std::nullopt;
}

std::optional<Scope> scope_of(std::string_view name) {
    if (name == "user") {
        return Scope::User;
    }
    if (name == "machine") {
        return Scope::Machine;
    }
    if (name == "any") {
        return Scope::Any;
    }
    return std::nullopt;
}

bool allowed(Verb verb, std::string_view option) {
    if (option == "--trace") {
        return true;
    }
    const bool changes = verb == Verb::Install || verb == Verb::Upgrade || verb == Verb::Uninstall;
    if (option == "--id" || option == "--source") {
        return verb != Verb::Probe;
    }
    if (option == "--scope") {
        return verb != Verb::Probe && verb != Verb::Show;
    }
    if (option == "--query" || option == "--exact" || option == "--limit") {
        return verb == Verb::Find;
    }
    if (option == "--versions") {
        return verb == Verb::Find || verb == Verb::Show;
    }
    if (option == "--upgrades") {
        return verb == Verb::List;
    }
    if (option == "--version" || option == "--interactive" || option == "--force" || option == "--log" ||
        option == "--cancel-on-stdin") {
        return changes;
    }
    if (option == "--location" || option == "--override" || option == "--custom") {
        return verb == Verb::Install || verb == Verb::Upgrade;
    }
    return false;
}

bool takes_value(std::string_view option) {
    return option == "--id" || option == "--query" || option == "--version" || option == "--source" ||
           option == "--scope" || option == "--location" || option == "--log" || option == "--override" ||
           option == "--custom" || option == "--limit";
}

std::optional<UsageError> apply(Request& r, std::string_view option, const std::string& value) {
    if (option == "--id") {
        r.id = value;
    } else if (option == "--query") {
        r.query = value;
    } else if (option == "--version") {
        r.version = value;
    } else if (option == "--source") {
        r.source = value;
    } else if (option == "--location") {
        r.location = value;
    } else if (option == "--log") {
        r.log_path = value;
    } else if (option == "--override") {
        r.override_args = value;
    } else if (option == "--custom") {
        r.custom_args = value;
    } else if (option == "--scope") {
        const auto scope = scope_of(value);
        if (!scope) {
            return UsageError{"--scope takes user, machine or any, not '" + value + "'"};
        }
        r.scope = *scope;
    } else if (option == "--limit") {
        unsigned limit = 0;
        const auto* end = value.data() + value.size();
        const auto [ptr, ec] = std::from_chars(value.data(), end, limit);
        if (ec != std::errc{} || ptr != end || limit == 0) {
            return UsageError{"--limit takes a positive number, not '" + value + "'"};
        }
        r.limit = limit;
    } else if (option == "--exact") {
        r.exact = true;
    } else if (option == "--upgrades") {
        r.upgrades_only = true;
    } else if (option == "--versions") {
        r.versions = true;
    } else if (option == "--interactive") {
        r.interactive = true;
    } else if (option == "--force") {
        r.force = true;
    } else if (option == "--cancel-on-stdin") {
        r.cancel_on_stdin = true;
    } else if (option == "--trace") {
        r.trace = true;
    }
    return std::nullopt;
}

std::optional<UsageError> check_complete(const Request& r) {
    switch (r.verb) {
    case Verb::Find:
        if (r.id.empty() && r.query.empty()) {
            return UsageError{"find needs --id or --query"};
        }
        break;
    case Verb::Show:
    case Verb::Install:
    case Verb::Upgrade:
    case Verb::Uninstall:
        if (r.id.empty()) {
            return UsageError{std::string{RequestParser::verb_name(r.verb)} + " needs --id"};
        }
        break;
    case Verb::Probe:
    case Verb::List:
        break;
    }
    return std::nullopt;
}

}

std::variant<Request, UsageError> RequestParser::parse(const std::vector<std::string>& args) {
    if (args.empty()) {
        return UsageError{"no command"};
    }
    if (args.front() == "--help" || args.front() == "help") {
        Request help;
        help.help = true;
        return help;
    }
    const auto verb = verb_of(args.front());
    if (!verb) {
        return UsageError{"unknown command '" + args.front() + "'"};
    }
    Request r;
    r.verb = *verb;
    for (std::size_t i = 1; i < args.size(); ++i) {
        std::string_view arg = args[i];
        std::string value;
        bool inline_value = false;
        if (const auto eq = arg.find('='); arg.starts_with("--") && eq != std::string_view::npos) {
            value = std::string{arg.substr(eq + 1)};
            arg = arg.substr(0, eq);
            inline_value = true;
        }
        if (!allowed(r.verb, arg)) {
            return UsageError{std::string{verb_name(r.verb)} + " does not take '" + std::string{arg} + "'"};
        }
        if (takes_value(arg)) {
            if (!inline_value) {
                if (i + 1 >= args.size()) {
                    return UsageError{std::string{arg} + " needs a value"};
                }
                value = args[++i];
            }
        } else if (inline_value) {
            return UsageError{std::string{arg} + " takes no value"};
        }
        if (auto error = apply(r, arg, value)) {
            return *error;
        }
    }
    if (auto error = check_complete(r)) {
        return *error;
    }
    return r;
}

std::string_view RequestParser::usage() {
    return "usage: lsw-agent --winget <command> [options]\n"
           "  probe                                   activate the Windows Package Manager COM server\n"
           "  find --id ID | --query TEXT [--exact] [--source NAME] [--limit N] [--versions]\n"
           "  show --id ID [--source NAME] [--versions]    manifest, scopes and architectures\n"
           "  list [--id ID] [--upgrades] [--source NAME] [--scope user|machine]\n"
           "  install|upgrade --id ID [--version V] [--source NAME] [--scope user|machine]\n"
           "                  [--interactive] [--force] [--location DIR] [--log FILE]\n"
           "                  [--override ARGS] [--custom ARGS] [--cancel-on-stdin]\n"
           "  uninstall --id ID [--version V] [--source NAME] [--scope user|machine]\n"
           "            [--interactive] [--force] [--log FILE] [--cancel-on-stdin]\n"
           "Every command takes --trace (delegate calls on stderr).\n"
           "Writes one JSON object per line on stdout. --cancel-on-stdin cancels the operation when\n"
           "stdin closes or a line 'cancel' arrives. Exit: 0 done, 1 failed, 2 usage, 3 COM API\n"
           "unavailable (use winget.exe), 4 cancelled.\n";
}

std::string_view RequestParser::verb_name(Verb verb) {
    for (const auto& v : kVerbs) {
        if (v.verb == verb) {
            return v.name;
        }
    }
    return "?";
}

std::string_view RequestParser::scope_name(Scope scope) {
    switch (scope) {
    case Scope::User:
        return "user";
    case Scope::Machine:
        return "machine";
    case Scope::Any:
        break;
    }
    return "any";
}

bool RequestParser::is_cancel_line(std::string_view line) {
    while (!line.empty() && (line.back() == '\r' || line.back() == '\n' || line.back() == ' ')) {
        line.remove_suffix(1);
    }
    while (!line.empty() && line.front() == ' ') {
        line.remove_prefix(1);
    }
    return line == "cancel";
}

}
