#include "lsw/agent/pkg/winget_stream.hpp"

#include "lsw/agent/pkg/winget_output.hpp"
#include "lsw/agent/pkg/winget_strings.hpp"
#include "lsw/agent/pkg/winget_table.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <regex>

namespace lsw::agent::pkg {

namespace {

constexpr char kEsc = '\x1b';
constexpr char kBel = '\x07';

std::uint64_t scale(double value, std::string_view unit) {
    double factor = 1.0;
    if (unit == "KB") {
        factor = 1024.0;
    } else if (unit == "MB") {
        factor = 1024.0 * 1024.0;
    } else if (unit == "GB") {
        factor = 1024.0 * 1024.0 * 1024.0;
    } else if (unit == "TB") {
        factor = 1024.0 * 1024.0 * 1024.0 * 1024.0;
    }
    return static_cast<std::uint64_t>(std::llround(value * factor));
}

bool starts_with(std::string_view s, std::string_view prefix) {
    return s.size() >= prefix.size() && s.substr(0, prefix.size()) == prefix;
}

std::string utf8(const std::u32string& text) {
    std::string out;
    for (const char32_t c : text) {
        if (c < 0x80) {
            out.push_back(static_cast<char>(c));
        } else if (c < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (c >> 6)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else if (c < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (c >> 12)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (c >> 18)));
            out.push_back(static_cast<char>(0x80 | ((c >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((c >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (c & 0x3F)));
        }
    }
    while (!out.empty() && out.back() == ' ') {
        out.pop_back();
    }
    return out;
}

std::vector<int> numbers(const std::string& params) {
    std::vector<int> out;
    std::string current;
    for (const char c : params) {
        if (c == ';') {
            out.push_back(current.empty() ? 0 : std::atoi(current.c_str()));
            current.clear();
        } else if (c >= '0' && c <= '9') {
            current.push_back(c);
        }
    }
    out.push_back(current.empty() ? 0 : std::atoi(current.c_str()));
    return out;
}

std::size_t at_least_one(int n) {
    return static_cast<std::size_t>(std::max(n, 1));
}

}

WingetStream::WingetStream(std::string id) : id_(std::move(id)) {}

bool WingetStream::take_changed() noexcept {
    return std::exchange(changed_, false);
}

std::optional<std::pair<std::uint64_t, std::uint64_t>> WingetStream::progress(std::string_view line) {
    static const std::regex kBytes{
        R"((\d+(?:\.\d+)?)\s*(B|KB|MB|GB|TB)\s*/\s*(\d+(?:\.\d+)?)\s*(B|KB|MB|GB|TB))"};
    const std::string s{line};
    std::smatch m;
    if (!std::regex_search(s, m, kBytes)) {
        return std::nullopt;
    }
    const auto done = scale(std::strtod(m[1].str().c_str(), nullptr), m[2].str());
    const auto total = scale(std::strtod(m[3].str().c_str(), nullptr), m[4].str());
    return std::make_pair(std::min(done, total), total);
}

bool WingetStream::noise(std::string_view line) {
    const std::string t = WingetTable::trim(line);
    if (t.empty()) {
        return true;
    }
    if (std::all_of(t.begin(), t.end(), [](char c) {
            return c == '-' || c == '\\' || c == '|' || c == '/' || c == ' ';
        })) {
        return true;
    }
    if (progress(t)) {
        return true;
    }
    static const std::string kBlocks[] = {"\xE2\x96\x88", "\xE2\x96\x92", "\xE2\x96\x91",
                                          "\xE2\x96\x93"};
    return std::any_of(std::begin(kBlocks), std::end(kBlocks),
                       [&](const std::string& b) { return starts_with(t, b); });
}

void WingetStream::look_at(const std::string& line, bool finished) {
    if (const auto p = progress(line)) {
        if (bytes_ != p->first || total_ != p->second) {
            bytes_ = p->first;
            total_ = p->second;
            changed_ = true;
        }
        if (phase_ == Phase::Starting) {
            phase_ = Phase::Downloading;
            changed_ = true;
        }
    }
    if (!finished) {
        return;
    }
    const std::string t = WingetTable::trim(line);
    using Text = WingetStrings::Text;
    if (WingetStrings::starts(t, Text::Downloading) && phase_ == Phase::Starting) {
        phase_ = Phase::Downloading;
        changed_ = true;
    } else if ((WingetStrings::starts(t, Text::StartingInstall) ||
                WingetStrings::starts(t, Text::StartingUninstall) ||
                WingetStrings::starts(t, Text::HashVerified)) &&
               phase_ != Phase::Installing) {
        phase_ = Phase::Installing;
        changed_ = true;
    }
    if (name_.empty()) {
        if (const auto f = WingetOutput::found(t, id_)) {
            name_ = f->name;
            version_ = f->version;
            changed_ = changed_ || !name_.empty();
        }
    }
}

std::u32string& WingetStream::row() {
    while (rows_.size() <= cursor_row_) {
        rows_.emplace_back();
    }
    return rows_[cursor_row_];
}

void WingetStream::line_feed() {
    ++cursor_row_;
    (void)row();
    if (cursor_row_ >= top_ + kHeight) {
        top_ = cursor_row_ + 1 - kHeight;
    }
}

std::string WingetStream::emit(std::size_t index) {
    const std::string line = utf8(rows_[index]);
    look_at(line, true);
    return noise(line) ? std::string{} : line + "\n";
}

void WingetStream::emit_rows_above_cursor() {
    while (emitted_ < cursor_row_ && emitted_ < rows_.size()) {
        out_ += emit(emitted_++);
    }
}

void WingetStream::codepoint(char32_t c) {
    if (cursor_col_ >= kWidth) {
        cursor_col_ = 0;
        line_feed();
    }
    std::u32string& r = row();
    if (r.size() <= cursor_col_) {
        r.resize(cursor_col_ + 1, U' ');
    }
    r[cursor_col_++] = c;
}

void WingetStream::control(char c) {
    switch (c) {
    case '\r':
        cursor_col_ = 0;
        break;
    case '\n':
        line_feed();
        break;
    case '\b':
        if (cursor_col_ > 0) {
            --cursor_col_;
        }
        break;
    case '\t':
        cursor_col_ = std::min(kWidth - 1, (cursor_col_ / 8 + 1) * 8);
        break;
    default:
        break;
    }
}

void WingetStream::csi(char final_byte) {
    if (!params_.empty() && (params_.front() == '?' || params_.front() == '>')) {
        return;
    }
    const auto n = numbers(params_);
    std::u32string& r = row();
    switch (final_byte) {
    case 'H':
    case 'f': {
        cursor_row_ = top_ + at_least_one(n[0]) - 1;
        cursor_col_ = std::min(kWidth - 1, at_least_one(n.size() > 1 ? n[1] : 0) - 1);
        (void)row();
        break;
    }
    case 'A':
        cursor_row_ = std::max(top_, cursor_row_ - std::min(cursor_row_, at_least_one(n[0])));
        break;
    case 'B':
        for (std::size_t i = 0; i < at_least_one(n[0]); ++i) {
            line_feed();
        }
        break;
    case 'C':
        cursor_col_ = std::min(kWidth - 1, cursor_col_ + at_least_one(n[0]));
        break;
    case 'D':
        cursor_col_ -= std::min(cursor_col_, at_least_one(n[0]));
        break;
    case 'G':
        cursor_col_ = std::min(kWidth - 1, at_least_one(n[0]) - 1);
        break;
    case 'K':
        if (n[0] == 0) {
            if (r.size() > cursor_col_) {
                r.resize(cursor_col_);
            }
        } else if (n[0] == 1) {
            for (std::size_t i = 0; i <= cursor_col_ && i < r.size(); ++i) {
                r[i] = U' ';
            }
        } else {
            r.clear();
        }
        break;
    case 'X':
        for (std::size_t i = cursor_col_; i < cursor_col_ + at_least_one(n[0]) && i < r.size(); ++i) {
            r[i] = U' ';
        }
        break;
    default:
        break;
    }
}

std::string WingetStream::feed(std::string_view bytes) {
    for (const char c : bytes) {
        switch (vt_) {
        case Vt::Text: {
            const auto u = static_cast<unsigned char>(c);
            if (c == kEsc) {
                pending_utf8_.clear();
                vt_ = Vt::Escape;
            } else if (u < 0x20 || u == 0x7F) {
                pending_utf8_.clear();
                control(c);
            } else if (u < 0x80) {
                pending_utf8_.clear();
                codepoint(u);
            } else {
                if ((u & 0xC0) != 0x80) {
                    pending_utf8_.clear();
                }
                pending_utf8_.push_back(c);
                const auto lead = static_cast<unsigned char>(pending_utf8_[0]);
                const std::size_t need = lead >= 0xF0 ? 4 : lead >= 0xE0 ? 3 : 2;
                if (pending_utf8_.size() >= need) {
                    char32_t cp = lead & (0x7F >> need);
                    for (std::size_t i = 1; i < need; ++i) {
                        cp = (cp << 6) | (static_cast<unsigned char>(pending_utf8_[i]) & 0x3F);
                    }
                    pending_utf8_.clear();
                    codepoint(cp);
                }
            }
            break;
        }
        case Vt::Escape:
            if (c == '[') {
                vt_ = Vt::Csi;
                params_.clear();
            } else if (c == ']') {
                vt_ = Vt::Osc;
            } else if (c >= 0x20 && c <= 0x2F) {
                vt_ = Vt::Intermediate;
            } else {
                vt_ = Vt::Text;
            }
            break;
        case Vt::Intermediate:
            if (c < 0x20 || c > 0x2F) {
                vt_ = Vt::Text;
            }
            break;
        case Vt::Csi:
            if (c >= 0x40 && c <= 0x7E) {
                csi(c);
                vt_ = Vt::Text;
            } else {
                params_.push_back(c);
            }
            break;
        case Vt::Osc:
            if (c == kBel) {
                vt_ = Vt::Text;
            } else if (c == kEsc) {
                vt_ = Vt::OscEscape;
            }
            break;
        case Vt::OscEscape:
            vt_ = c == '\\' ? Vt::Text : Vt::Osc;
            break;
        }
    }
    emit_rows_above_cursor();
    look_at(utf8(row()), false);
    return std::exchange(out_, {});
}

std::string WingetStream::finish() {
    std::string out;
    while (emitted_ < rows_.size()) {
        out += emit(emitted_++);
    }
    return out;
}

}
