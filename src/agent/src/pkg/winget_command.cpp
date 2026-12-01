#include "lsw/agent/pkg/winget_command.hpp"

namespace lsw::agent::pkg {

namespace {

constexpr const char* kSourceAgreements = "--accept-source-agreements";
constexpr const char* kPackageAgreements = "--accept-package-agreements";
constexpr const char* kNoPrompts = "--disable-interactivity";

void add_source(WingetCommand::Args& args, const std::optional<std::string>& source) {
    if (source && !source->empty()) {
        args.insert(args.end(), {"--source", *source});
    }
}

void quiet(WingetCommand::Args& args) {
    args.insert(args.end(), {kSourceAgreements, kNoPrompts});
}

}

std::string WingetCommand::quote(std::string_view arg) {
    if (!arg.empty() && arg.find_first_of(" \t\n\v\"") == std::string_view::npos) {
        return std::string{arg};
    }
    std::string out = "\"";
    std::size_t backslashes = 0;
    for (const char c : arg) {
        if (c == '\\') {
            ++backslashes;
            continue;
        }
        if (c == '"') {
            out.append(backslashes * 2 + 1, '\\');
        } else {
            out.append(backslashes, '\\');
        }
        backslashes = 0;
        out.push_back(c);
    }
    out.append(backslashes * 2, '\\');
    out.push_back('"');
    return out;
}

std::string WingetCommand::command_line(std::string_view exe, const Args& args) {
    std::string out = quote(exe);
    for (const auto& a : args) {
        out += ' ';
        out += quote(a);
    }
    return out;
}

WingetCommand::Args WingetCommand::version() {
    return {"--version"};
}

WingetCommand::Args WingetCommand::sources() {
    return {"source", "list", kNoPrompts};
}

WingetCommand::Args WingetCommand::source(std::string_view name) {
    return {"source", "list", "--name", std::string{name}, kNoPrompts};
}

WingetCommand::Args WingetCommand::source_update() {
    return {"source", "update", kNoPrompts};
}

WingetCommand::Args WingetCommand::search(std::string_view query,
                                          const std::optional<std::string>& source, bool exact,
                                          int count) {
    Args args{"search", "--query", std::string{query}};
    add_source(args, source);
    if (exact) {
        args.emplace_back("--exact");
    }
    args.insert(args.end(), {"--count", std::to_string(count)});
    quiet(args);
    return args;
}

WingetCommand::Args WingetCommand::show(std::string_view id,
                                        const std::optional<std::string>& source, bool versions) {
    Args args{"show", "--id", std::string{id}, "--exact"};
    add_source(args, source);
    if (versions) {
        args.emplace_back("--versions");
    }
    quiet(args);
    return args;
}

WingetCommand::Args WingetCommand::show_for(std::string_view id,
                                            const std::optional<std::string>& source,
                                            std::string_view option, std::string_view value) {
    Args args{"show", "--id", std::string{id}, "--exact", std::string{option}, std::string{value}};
    add_source(args, source);
    quiet(args);
    return args;
}

WingetCommand::Args WingetCommand::list(const std::optional<std::string>& id, bool upgrades_only,
                                        const std::optional<std::string>& scope) {
    Args args{"list"};
    if (id) {
        args.insert(args.end(), {"--id", *id, "--exact"});
    }
    if (scope) {
        args.insert(args.end(), {"--scope", *scope});
    }
    if (upgrades_only) {
        args.emplace_back("--upgrade-available");
    }
    quiet(args);
    return args;
}

WingetCommand::Args WingetCommand::pins() {
    Args args{"pin", "list"};
    quiet(args);
    return args;
}

WingetCommand::Args WingetCommand::pin_add(std::string_view id,
                                           const std::optional<std::string>& version) {
    Args args{"pin", "add", "--id", std::string{id}, "--exact", "--force"};
    if (version) {
        args.insert(args.end(), {"--version", *version});
    }
    quiet(args);
    return args;
}

WingetCommand::Args WingetCommand::pin_remove(std::string_view id) {
    Args args{"pin", "remove", "--id", std::string{id}, "--exact"};
    quiet(args);
    return args;
}

WingetCommand::Args WingetCommand::item(const PackageItem& item,
                                        const std::optional<std::string>& scope, bool interactive) {
    Args args{std::string{action_name(item.action)}, "--id", item.id, "--exact"};
    if (item.version) {
        args.insert(args.end(), {"--version", *item.version});
    }
    add_source(args, item.source);
    if (scope) {
        args.insert(args.end(), {"--scope", *scope});
    }
    if (interactive) {
        args.emplace_back("--interactive");
    } else {
        args.emplace_back("--silent");
    }
    if (item.action != Action::Uninstall) {
        args.emplace_back(kPackageAgreements);
    }
    args.emplace_back(kSourceAgreements);
    if (!interactive) {
        args.emplace_back(kNoPrompts);
    }
    return args;
}

}
