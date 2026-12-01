#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lsw::agent::pkg {
struct SearchHit {
    std::string id;
    std::string name;
    std::string version;
    std::string source;
    std::string match;
};

struct InstalledEntry {
    std::string name;
    std::string id;
    std::string version;
    std::optional<std::string> available;
    std::string source;
};

struct PinEntry {
    std::string id;
    std::string version;
    std::string source;
    std::string type;
    std::string pinned_version;
};

struct ShowInfo {
    std::string id;
    std::string name;
    std::string version;
    std::string publisher;
    std::string description;
    std::string license;
    std::string license_url;
    std::string homepage;
    std::string release_notes_url;
    std::string installer_type;
    std::string moniker;
    std::vector<std::string> tags;
    std::vector<std::string> dependencies;
};

struct FoundLine {
    std::string name;
    std::string version;
};

struct LocalStamp {
    int year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
};

// Parsers for what winget.exe prints with its output redirected (no console: full-width
// tables, no progress). Each takes the whole output, UTF-8.
class WingetOutput {
public:
    WingetOutput() = delete;

    static constexpr int kNoPackagesFound = static_cast<int>(0x8A150014);

    [[nodiscard]] static std::optional<std::string> version(std::string_view text);
    [[nodiscard]] static bool at_least(std::string_view version, int major, int minor);

    [[nodiscard]] static std::vector<SearchHit> search(std::string_view text,
                                                       std::string_view query,
                                                       std::string_view requested_source);
    [[nodiscard]] static std::vector<InstalledEntry> installed(std::string_view text);
    [[nodiscard]] static std::vector<PinEntry> pins(std::string_view text);
    [[nodiscard]] static std::optional<ShowInfo> show(std::string_view text);
    [[nodiscard]] static std::vector<std::string> versions(std::string_view text);
    [[nodiscard]] static std::vector<std::string> source_names(std::string_view text);
    [[nodiscard]] static std::optional<LocalStamp> source_updated(std::string_view text);

    [[nodiscard]] static std::optional<FoundLine> found(std::string_view text, std::string_view id);
    [[nodiscard]] static std::optional<int> installer_exit_code(std::string_view text);

    [[nodiscard]] static std::string match_kind(std::string_view cell, std::string_view id,
                                                std::string_view query);
};

}
