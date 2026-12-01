#include "lsw/agent/pkg/winget_table.hpp"

#include <algorithm>
#include <cctype>

namespace lsw::agent::pkg {

namespace {

constexpr std::size_t kLeastDashes = 3;

bool wide(char32_t c) {
    return (c >= 0x1100 && c <= 0x115F) || (c >= 0x2E80 && c <= 0x303E) ||
           (c >= 0x3041 && c <= 0x33FF) || (c >= 0x3400 && c <= 0x4DBF) ||
           (c >= 0x4E00 && c <= 0x9FFF) || (c >= 0xA000 && c <= 0xA4CF) ||
           (c >= 0xAC00 && c <= 0xD7A3) || (c >= 0xF900 && c <= 0xFAFF) ||
           (c >= 0xFE30 && c <= 0xFE4F) || (c >= 0xFF00 && c <= 0xFF60) ||
           (c >= 0xFFE0 && c <= 0xFFE6) || (c >= 0x1F300 && c <= 0x1F64F) ||
           (c >= 0x1F900 && c <= 0x1F9FF) || (c >= 0x20000 && c <= 0x3FFFD);
}

std::size_t sequence_length(unsigned char lead) {
    if (lead < 0x80) {
        return 1;
    }
    if ((lead >> 5) == 0x6) {
        return 2;
    }
    if ((lead >> 4) == 0xE) {
        return 3;
    }
    if ((lead >> 3) == 0x1E) {
        return 4;
    }
    return 1;
}

char32_t decode(std::string_view s, std::size_t at, std::size_t length) {
    const auto lead = static_cast<unsigned char>(s[at]);
    if (length == 1) {
        return lead;
    }
    char32_t c = lead & (0x7F >> length);
    for (std::size_t i = 1; i < length; ++i) {
        c = (c << 6) | (static_cast<unsigned char>(s[at + i]) & 0x3F);
    }
    return c;
}

bool dashes(std::string_view line) {
    const std::string t = WingetTable::trim(line);
    return t.size() >= kLeastDashes && std::all_of(t.begin(), t.end(), [](char c) { return c == '-'; });
}

}

DisplayLine::DisplayLine(std::string_view utf8) : text_(utf8) {
    std::size_t at = 0;
    while (at < text_.size()) {
        std::size_t length = sequence_length(static_cast<unsigned char>(text_[at]));
        if (at + length > text_.size()) {
            length = 1;
        }
        const char32_t c = decode(text_, at, length);
        const bool space = c == U' ' || c == U'\t';
        columns_.push_back({at, length, space, false});
        if (wide(c)) {
            columns_.push_back({at, 0, false, true});
        }
        at += length;
    }
}

bool DisplayLine::blank_at(std::size_t column) const {
    return column >= columns_.size() || columns_[column].space;
}

std::string DisplayLine::slice(std::size_t from, std::size_t to) const {
    std::string out;
    for (std::size_t c = from; c < std::min(to, columns_.size()); ++c) {
        const Cell& cell = columns_[c];
        if (cell.continuation) {
            continue;
        }
        out.append(text_, cell.byte, cell.bytes);
    }
    return out;
}

std::vector<std::string> WingetTable::lines(std::string_view text) {
    std::vector<std::string> out;
    std::size_t start = 0;
    while (start <= text.size()) {
        std::size_t end = text.find('\n', start);
        if (end == std::string_view::npos) {
            end = text.size();
        }
        std::string line{text.substr(start, end - start)};
        while (!line.empty() && (line.back() == '\r')) {
            line.pop_back();
        }
        out.push_back(std::move(line));
        if (end == text.size()) {
            break;
        }
        start = end + 1;
    }
    while (!out.empty() && trim(out.back()).empty()) {
        out.pop_back();
    }
    return out;
}

std::string WingetTable::trim(std::string_view s) {
    const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
    std::size_t b = 0;
    std::size_t e = s.size();
    while (b < e && blank(s[b])) {
        ++b;
    }
    while (e > b && blank(s[e - 1])) {
        --e;
    }
    return std::string{s.substr(b, e - b)};
}

bool WingetTable::iequals(std::string_view a, std::string_view b) {
    return a.size() == b.size() &&
           std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
               return std::tolower(static_cast<unsigned char>(x)) ==
                      std::tolower(static_cast<unsigned char>(y));
           });
}

std::optional<std::size_t> WingetTable::find(std::initializer_list<std::string_view> names) const {
    for (std::size_t i = 0; i < headers_.size(); ++i) {
        for (const auto name : names) {
            if (iequals(headers_[i], name)) {
                return i;
            }
        }
    }
    return std::nullopt;
}

std::optional<WingetTable> WingetTable::parse(std::string_view text,
                                              std::size_t expected_columns) {
    const auto all = lines(text);
    std::size_t dash = 0;
    for (; dash < all.size(); ++dash) {
        if (dash > 0 && dashes(all[dash]) && !trim(all[dash - 1]).empty()) {
            break;
        }
    }
    if (dash >= all.size()) {
        return std::nullopt;
    }
    const DisplayLine header{all[dash - 1]};
    const std::size_t table_width = DisplayLine{trim(all[dash])}.width();

    std::vector<DisplayLine> candidates;
    for (std::size_t next = dash + 1; next < all.size(); ++next) {
        const std::string& line = all[next];
        if (trim(line).empty() || line.front() == '<') {
            break;
        }
        DisplayLine row{line};
        if (row.width() > table_width || row.blank_at(0)) {
            break;
        }
        candidates.push_back(std::move(row));
    }

    std::vector<std::size_t> starts;
    for (std::size_t c = 0; c < header.width(); ++c) {
        if (!header.blank_at(c) && (c == 0 || header.blank_at(c - 1))) {
            starts.push_back(c);
        }
    }
    if (starts.empty()) {
        return std::nullopt;
    }

    std::vector<std::size_t> bounds;
    for (;;) {
        bounds.clear();
        for (const std::size_t s : starts) {
            const bool fits = s == 0 || std::all_of(candidates.begin(), candidates.end(),
                                                    [&](const DisplayLine& r) {
                                                        return r.blank_at(s - 1);
                                                    });
            if (fits) {
                bounds.push_back(s);
            }
        }
        if (bounds.size() < 2 || candidates.empty()) {
            break;
        }
        const std::size_t second_end = bounds.size() > 2 ? bounds[2] : table_width + 1;
        const auto& last = candidates.back();
        if (!trim(last.slice(bounds[1], second_end)).empty()) {
            break;
        }
        candidates.pop_back();
    }

    const auto empty_column = [&](std::size_t index) {
        const std::size_t from = bounds[index];
        const std::size_t to = index + 1 < bounds.size() ? bounds[index + 1] : table_width + 1;
        return std::all_of(candidates.begin(), candidates.end(), [&](const DisplayLine& r) {
            return trim(r.slice(from, to)).empty();
        });
    };
    const auto single_gap = [&](std::size_t index) {
        const std::size_t b = bounds[index];
        return b >= 2 && header.blank_at(b - 1) && !header.blank_at(b - 2);
    };
    while (expected_columns > 0 && bounds.size() > expected_columns) {
        std::optional<std::size_t> merge;
        for (std::size_t i = bounds.size() - 1; i > 0; --i) {
            if (single_gap(i) && empty_column(i)) {
                merge = i;
                break;
            }
        }
        if (!merge) {
            for (std::size_t i = bounds.size() - 1; i > 0; --i) {
                if (single_gap(i)) {
                    merge = i;
                    break;
                }
            }
        }
        if (!merge) {
            break;
        }
        bounds.erase(bounds.begin() + static_cast<std::ptrdiff_t>(*merge));
    }

    WingetTable table;
    const std::size_t end = std::max(header.width(), table_width) + 1;
    for (std::size_t i = 0; i < bounds.size(); ++i) {
        const std::size_t to = i + 1 < bounds.size() ? bounds[i + 1] : end;
        table.headers_.push_back(trim(header.slice(bounds[i], to)));
    }
    for (const auto& row : candidates) {
        std::vector<std::string> cells;
        for (std::size_t i = 0; i < bounds.size(); ++i) {
            const std::size_t to = i + 1 < bounds.size() ? bounds[i + 1] : row.width() + 1;
            cells.push_back(trim(row.slice(bounds[i], to)));
        }
        table.rows_.push_back(std::move(cells));
    }
    for (std::size_t i = dash + 1 + candidates.size(); i < all.size(); ++i) {
        if (!trim(all[i]).empty()) {
            table.notes_.push_back(trim(all[i]));
        }
    }
    return table;
}

}
