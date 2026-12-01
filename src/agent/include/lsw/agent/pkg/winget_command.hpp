#pragma once

#include "lsw/agent/pkg/package_job.hpp"

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lsw::agent::pkg {
// The winget.exe arguments of each operation, and their Windows command line.
class WingetCommand {
public:
    WingetCommand() = delete;

    using Args = std::vector<std::string>;

    [[nodiscard]] static std::string quote(std::string_view arg);
    [[nodiscard]] static std::string command_line(std::string_view exe, const Args& args);

    [[nodiscard]] static Args version();
    [[nodiscard]] static Args sources();
    [[nodiscard]] static Args source(std::string_view name);
    [[nodiscard]] static Args source_update();
    [[nodiscard]] static Args search(std::string_view query, const std::optional<std::string>& source,
                                     bool exact, int count);
    [[nodiscard]] static Args show(std::string_view id, const std::optional<std::string>& source,
                                   bool versions);
    [[nodiscard]] static Args show_for(std::string_view id, const std::optional<std::string>& source,
                                       std::string_view option, std::string_view value);
    [[nodiscard]] static Args list(const std::optional<std::string>& id, bool upgrades_only,
                                   const std::optional<std::string>& scope = std::nullopt);
    [[nodiscard]] static Args pins();
    [[nodiscard]] static Args pin_add(std::string_view id, const std::optional<std::string>& version);
    [[nodiscard]] static Args pin_remove(std::string_view id);
    [[nodiscard]] static Args item(const PackageItem& item, const std::optional<std::string>& scope,
                                   bool interactive);
};

}
