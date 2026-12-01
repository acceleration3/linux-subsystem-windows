#pragma once

#include <cstddef>
#include <initializer_list>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lsw::agent::pkg {
// A table winget prints with its output redirected: a header line, a line of dashes, rows padded
// to the widest cell of each column (measured in display columns), then free-form notes.
class WingetTable {
public:
    // expected_columns > 0 merges header words that only look like column starts (a two-word
    // header such as "Pinned version" whose cells are all shorter than the first word).
    [[nodiscard]] static std::optional<WingetTable> parse(std::string_view text,
                                                          std::size_t expected_columns = 0);

    [[nodiscard]] const std::vector<std::string>& headers() const noexcept { return headers_; }
    [[nodiscard]] const std::vector<std::vector<std::string>>& rows() const noexcept {
        return rows_;
    }
    [[nodiscard]] const std::vector<std::string>& notes() const noexcept { return notes_; }

    // The column whose header is one of the names (compared without case), if any.
    [[nodiscard]] std::optional<std::size_t> find(std::initializer_list<std::string_view> names) const;

    [[nodiscard]] static std::vector<std::string> lines(std::string_view text);
    [[nodiscard]] static std::string trim(std::string_view s);
    [[nodiscard]] static bool iequals(std::string_view a, std::string_view b);

private:
    std::vector<std::string> headers_;
    std::vector<std::vector<std::string>> rows_;
    std::vector<std::string> notes_;
};

// A line of UTF-8 text cut at display columns: East Asian wide characters take two.
class DisplayLine {
public:
    explicit DisplayLine(std::string_view utf8);

    [[nodiscard]] std::size_t width() const noexcept { return columns_.size(); }
    [[nodiscard]] bool blank_at(std::size_t column) const;
    [[nodiscard]] std::string slice(std::size_t from, std::size_t to) const;

private:
    struct Cell {
        std::size_t byte = 0;
        std::size_t bytes = 0;
        bool space = false;
        bool continuation = false;
    };
    std::string text_;
    std::vector<Cell> columns_;
};

}
