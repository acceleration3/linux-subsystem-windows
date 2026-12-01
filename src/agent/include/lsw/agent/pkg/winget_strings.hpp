#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>

namespace lsw::agent::pkg {
// The words of winget.exe's output the agent reads, in every language winget ships (its winget.resw
// files, through scripts/winget_strings_gen.py), so that a guest in German or Japanese reads its
// phases, installer exit codes, table headers and `winget show` labels as an English one does.
class WingetStrings {
public:
    enum class Text : std::uint8_t {
        Downloading,
        StartingInstall,
        StartingUninstall,
        HashVerified,
        InstallerFailed,
        MatchHeader,
        SourceHeader,
        AvailableHeader,
        UpdatedRow,
        VersionLabel,
        PublisherLabel,
        DescriptionLabel,
        LicenseLabel,
        LicenseUrlLabel,
        HomepageLabel,
        ReleaseNotesUrlLabel,
        MonikerLabel,
        TagsLabel,
        InstallerLabel,
        InstallerTypeLabel,
        PackageDependenciesLabel,
    };

    // A label line split at its colon (':' or the full-width '：'), each side trimmed.
    struct Labelled {
        std::string label;
        std::string value;
    };

    // Every translation of `text`, English first.
    [[nodiscard]] static std::span<const std::string_view> all(Text text) noexcept;

    // Whether `line` starts with `text` in any language (ASCII letters in any case).
    [[nodiscard]] static bool starts(std::string_view line, Text text);
    // Whether `cell` is `text` in any language (ASCII letters in any case).
    [[nodiscard]] static bool is(std::string_view cell, Text text);
    // The number right after `text` in any language anywhere in `output`, past spaces and quotes.
    [[nodiscard]] static std::optional<int> number_after(std::string_view output, Text text);
    [[nodiscard]] static std::optional<Labelled> split_label(std::string_view line);
    // Which `winget show` label `label` (without its colon) is, in any language.
    [[nodiscard]] static std::optional<Text> label_of(std::string_view label);
};

}  // namespace lsw::agent::pkg
