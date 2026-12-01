#include "lsw/agent/pkg/winget_strings.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <charconv>

namespace lsw::agent::pkg {

namespace {

constexpr std::string_view kFullWidthColon = "\xEF\xBC\x9A";
constexpr std::array<std::string_view, 4> kBlanks = {" ", "\t", "\xC2\xA0", "\xE2\x80\xAF"};
constexpr std::array<std::string_view, 6> kQuotes = {
    "'", "\"", "\xE2\x80\x9E", "\xE2\x80\x9C", "\xC2\xAB", "\xE2\x80\x99",
};

char fold(char c) {
    return static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
}

bool same(std::string_view a, std::string_view b) {
    return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(),
                                              [](char x, char y) { return fold(x) == fold(y); });
}

std::size_t find_folded(std::string_view hay, std::string_view needle) {
    if (needle.empty() || needle.size() > hay.size()) {
        return std::string_view::npos;
    }
    for (std::size_t at = 0; at + needle.size() <= hay.size(); ++at) {
        if (same(hay.substr(at, needle.size()), needle)) {
            return at;
        }
    }
    return std::string_view::npos;
}

template<std::size_t N>
std::size_t skip_any(std::string_view s, std::size_t at,
                     const std::array<std::string_view, N>& set) {
    bool moved = true;
    while (moved) {
        moved = false;
        for (const auto token : set) {
            if (s.substr(at, token.size()) == token) {
                at += token.size();
                moved = true;
            }
        }
    }
    return at;
}

std::string_view trim(std::string_view s) {
    const std::size_t from = skip_any(s, 0, kBlanks);
    s.remove_prefix(from);
    bool moved = true;
    while (moved && !s.empty()) {
        moved = false;
        for (const auto token : kBlanks) {
            if (s.size() >= token.size() && s.substr(s.size() - token.size()) == token) {
                s.remove_suffix(token.size());
                moved = true;
            }
        }
    }
    return s;
}

}  // namespace

bool WingetStrings::starts(std::string_view line, Text text) {
    const auto t = trim(line);
    const auto translations = all(text);
    return std::ranges::any_of(translations, [&](std::string_view word) {
        return t.size() >= word.size() && same(t.substr(0, word.size()), word);
    });
}

bool WingetStrings::is(std::string_view cell, Text text) {
    const auto t = trim(cell);
    const auto translations = all(text);
    return std::ranges::any_of(translations, [&](std::string_view word) { return same(t, word); });
}

std::optional<int> WingetStrings::number_after(std::string_view output, Text text) {
    for (const auto word : all(text)) {
        std::size_t from = 0;
        while (from < output.size()) {
            const std::size_t hit = find_folded(output.substr(from), word);
            if (hit == std::string_view::npos) {
                break;
            }
            std::size_t at = from + hit + word.size();
            at = skip_any(output, at, kBlanks);
            at = skip_any(output, at, kQuotes);
            int value = 0;
            const char* first = output.data() + at;
            const char* last = output.data() + output.size();
            if (const auto [end, ec] = std::from_chars(first, last, value);
                ec == std::errc{} && end != first) {
                return value;
            }
            from = from + hit + word.size();
        }
    }
    return std::nullopt;
}

std::optional<WingetStrings::Labelled> WingetStrings::split_label(std::string_view line) {
    const std::size_t ascii = line.find(':');
    const std::size_t wide = line.find(kFullWidthColon);
    const std::size_t colon = std::min(ascii, wide);
    if (colon == std::string_view::npos) {
        return std::nullopt;
    }
    const std::size_t width = colon == wide ? kFullWidthColon.size() : 1;
    return Labelled{.label = std::string{trim(line.substr(0, colon))},
                    .value = std::string{trim(line.substr(colon + width))}};
}

std::optional<WingetStrings::Text> WingetStrings::label_of(std::string_view label) {
    for (const Text t : {
             Text::VersionLabel,
             Text::PublisherLabel,
             Text::DescriptionLabel,
             Text::LicenseLabel,
             Text::LicenseUrlLabel,
             Text::HomepageLabel,
             Text::ReleaseNotesUrlLabel,
             Text::MonikerLabel,
             Text::TagsLabel,
             Text::InstallerLabel,
             Text::InstallerTypeLabel,
             Text::PackageDependenciesLabel,
         }) {
        if (is(label, t)) {
            return t;
        }
    }
    return std::nullopt;
}

}  // namespace lsw::agent::pkg
