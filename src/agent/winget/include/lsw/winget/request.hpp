#pragma once

#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace lsw::winget {
enum class Verb { Probe, Find, Show, List, Install, Upgrade, Uninstall };
enum class Scope { Any, User, Machine };

// One run of lsw-agent.exe --winget: what to do and to which package, in winget's own words where it has them.
struct Request {
    Verb verb = Verb::Probe;
    std::string id;
    std::string query;
    std::string version;
    std::string source;
    std::string location;
    std::string log_path;
    std::string override_args;
    std::string custom_args;
    Scope scope = Scope::Any;
    unsigned limit = 0;
    bool exact = false;
    bool upgrades_only = false;
    bool versions = false;
    bool interactive = false;
    bool force = false;
    bool cancel_on_stdin = false;
    bool trace = false;
    bool help = false;

    [[nodiscard]] bool changes_packages() const noexcept {
        return verb == Verb::Install || verb == Verb::Upgrade || verb == Verb::Uninstall;
    }
};

struct UsageError {
    std::string message;
};

class RequestParser {
public:
    RequestParser() = delete;

    // args excludes the program name.
    [[nodiscard]] static std::variant<Request, UsageError> parse(const std::vector<std::string>& args);
    [[nodiscard]] static std::string_view usage();
    [[nodiscard]] static std::string_view verb_name(Verb verb);
    [[nodiscard]] static std::string_view scope_name(Scope scope);

    // A line on stdin that asks a running install, upgrade or uninstall to stop.
    [[nodiscard]] static bool is_cancel_line(std::string_view line);
};

}
