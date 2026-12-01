#include "lsw/agent/pkg/winget_output.hpp"

#include "lsw/agent/pkg/winget_strings.hpp"
#include "lsw/agent/pkg/winget_table.hpp"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <regex>

namespace lsw::agent::pkg {

namespace {

std::string lower(std::string_view s) {
    std::string out{s};
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool icontains(std::string_view hay, std::string_view needle) {
    return !needle.empty() && lower(hay).find(lower(needle)) != std::string::npos;
}

std::size_t indent_of(std::string_view line) {
    std::size_t n = 0;
    while (n < line.size() && (line[n] == ' ' || line[n] == '\t')) {
        ++n;
    }
    return n;
}

std::optional<std::size_t> column(const WingetTable& table, WingetStrings::Text header) {
    const auto& headers = table.headers();
    for (std::size_t i = 0; i < headers.size(); ++i) {
        if (WingetStrings::is(headers[i], header)) {
            return i;
        }
    }
    return std::nullopt;
}

const std::string& cell(const std::vector<std::string>& row, std::optional<std::size_t> at) {
    static const std::string kEmpty;
    return at && *at < row.size() ? row[*at] : kEmpty;
}

}

std::optional<std::string> WingetOutput::version(std::string_view text) {
    for (const auto& line : WingetTable::lines(text)) {
        std::string t = WingetTable::trim(line);
        if (t.empty()) {
            continue;
        }
        if (t.front() == 'v' || t.front() == 'V') {
            t.erase(0, 1);
        }
        if (!t.empty() && std::isdigit(static_cast<unsigned char>(t.front())) != 0 &&
            t.find(' ') == std::string::npos) {
            return t;
        }
        return std::nullopt;
    }
    return std::nullopt;
}

bool WingetOutput::at_least(std::string_view version, int major, int minor) {
    int have_major = 0;
    int have_minor = 0;
    const std::string v{version};
    if (std::sscanf(v.c_str(), "%d.%d", &have_major, &have_minor) < 1) {
        return false;
    }
    return have_major > major || (have_major == major && have_minor >= minor);
}

std::string WingetOutput::match_kind(std::string_view cell_text, std::string_view id,
                                     std::string_view query) {
    const auto colon = cell_text.find(':');
    if (colon != std::string_view::npos) {
        const std::string key = lower(WingetTable::trim(cell_text.substr(0, colon)));
        if (key == "moniker") {
            return "moniker";
        }
        if (key == "tag") {
            return "tag";
        }
        if (key == "command") {
            return "command";
        }
        if (key == "name") {
            return "name";
        }
        return "id";
    }
    return icontains(id, query) ? "id" : "name";
}

std::vector<SearchHit> WingetOutput::search(std::string_view text, std::string_view query,
                                            std::string_view requested_source) {
    std::vector<SearchHit> out;
    const auto table = WingetTable::parse(text);
    if (!table || table->headers().size() < 3) {
        return out;
    }
    auto match = column(*table, WingetStrings::Text::MatchHeader);
    auto source = column(*table, WingetStrings::Text::SourceHeader);
    const std::size_t columns = table->headers().size();
    if (!match && !source) {
        if (columns >= 5) {
            match = 3;
            source = 4;
        } else if (columns == 4) {
            const bool looks_like_match =
                std::any_of(table->rows().begin(), table->rows().end(), [](const auto& row) {
                    return row[3].find(": ") != std::string::npos;
                });
            (looks_like_match ? match : source) = 3;
        }
    }
    for (const auto& row : table->rows()) {
        SearchHit hit;
        hit.name = row[0];
        hit.id = row[1];
        hit.version = row[2];
        hit.source = source ? cell(row, source) : std::string{requested_source};
        if (hit.source.empty()) {
            hit.source = std::string{requested_source};
        }
        hit.match = match_kind(cell(row, match), hit.id, query);
        if (!hit.id.empty()) {
            out.push_back(std::move(hit));
        }
    }
    return out;
}

std::vector<InstalledEntry> WingetOutput::installed(std::string_view text) {
    std::vector<InstalledEntry> out;
    const auto table = WingetTable::parse(text);
    if (!table || table->headers().size() < 3) {
        return out;
    }
    const std::size_t columns = table->headers().size();
    auto available = column(*table, WingetStrings::Text::AvailableHeader);
    auto source = column(*table, WingetStrings::Text::SourceHeader);
    if (!source && columns >= 4 && available != columns - 1) {
        source = columns - 1;
    }
    if (!available && columns >= 5) {
        available = 3;
    }
    for (const auto& row : table->rows()) {
        InstalledEntry e;
        e.name = row[0];
        e.id = row[1];
        e.version = row[2];
        if (const auto& a = cell(row, available); !a.empty()) {
            e.available = a;
        }
        e.source = cell(row, source);
        if (e.id.empty()) {
            continue;
        }
        const bool duplicate = std::any_of(out.begin(), out.end(), [&](const InstalledEntry& seen) {
            return seen.id == e.id && seen.version == e.version && seen.source == e.source;
        });
        if (!duplicate) {
            out.push_back(std::move(e));
        }
    }
    return out;
}

std::vector<PinEntry> WingetOutput::pins(std::string_view text) {
    std::vector<PinEntry> out;
    const auto table = WingetTable::parse(text, 6);
    if (!table || table->headers().size() < 5) {
        return out;
    }
    for (const auto& row : table->rows()) {
        PinEntry p;
        p.id = row[1];
        p.version = row[2];
        p.source = row[3];
        p.type = row[4];
        p.pinned_version = row.size() > 5 ? row[5] : std::string{};
        if (!p.id.empty()) {
            out.push_back(std::move(p));
        }
    }
    return out;
}

std::optional<ShowInfo> WingetOutput::show(std::string_view text) {
    const auto all = WingetTable::lines(text);
    std::size_t first = 0;
    ShowInfo info;
    for (; first < all.size(); ++first) {
        const std::string line = WingetTable::trim(all[first]);
        const auto open = line.rfind(" [");
        if (!line.empty() && line.back() == ']' && open != std::string::npos) {
            info.id = line.substr(open + 2, line.size() - open - 3);
            const auto space = line.find(' ');
            info.name = space < open ? line.substr(space + 1, open - space - 1) : std::string{};
            break;
        }
    }
    if (first >= all.size()) {
        return std::nullopt;
    }
    using Text = WingetStrings::Text;
    std::optional<Text> block;
    bool in_package_dependencies = false;
    std::size_t dependency_indent = 0;
    for (std::size_t i = first + 1; i < all.size(); ++i) {
        const std::string& raw = all[i];
        const std::size_t indent = indent_of(raw);
        const std::string line = WingetTable::trim(raw);
        if (indent == 0) {
            if (line.empty()) {
                continue;
            }
            const auto labelled = WingetStrings::split_label(line);
            if (!labelled) {
                block.reset();
                continue;
            }
            const auto key = WingetStrings::label_of(labelled->label);
            const std::string& value = labelled->value;
            block = value.empty() ? key : std::nullopt;
            if (!key) {
                continue;
            }
            switch (*key) {
            case Text::VersionLabel:
                info.version = value;
                break;
            case Text::PublisherLabel:
                info.publisher = value;
                break;
            case Text::DescriptionLabel:
                info.description = value;
                break;
            case Text::LicenseLabel:
                info.license = value;
                break;
            case Text::LicenseUrlLabel:
                info.license_url = value;
                break;
            case Text::HomepageLabel:
                info.homepage = value;
                break;
            case Text::ReleaseNotesUrlLabel:
                info.release_notes_url = value;
                break;
            case Text::MonikerLabel:
                info.moniker = value;
                break;
            default:
                break;
            }
            continue;
        }
        if (block == Text::DescriptionLabel) {
            if (!info.description.empty()) {
                info.description += '\n';
            }
            info.description += line;
        } else if (block == Text::TagsLabel) {
            if (!line.empty()) {
                info.tags.push_back(line);
            }
        } else if (block == Text::InstallerLabel) {
            if (in_package_dependencies && indent > dependency_indent) {
                const auto space = line.find(' ');
                if (!line.empty()) {
                    info.dependencies.push_back(line.substr(0, space));
                }
                continue;
            }
            in_package_dependencies = false;
            std::string stripped = line;
            if (!stripped.empty() && stripped.front() == '-') {
                stripped = WingetTable::trim(stripped.substr(1));
            }
            const auto labelled = WingetStrings::split_label(stripped);
            if (!labelled) {
                continue;
            }
            const auto key = WingetStrings::label_of(labelled->label);
            if (key == Text::InstallerTypeLabel) {
                info.installer_type = labelled->value;
            } else if (key == Text::PackageDependenciesLabel) {
                in_package_dependencies = true;
                dependency_indent = indent;
            }
        }
    }
    return info;
}

std::vector<std::string> WingetOutput::versions(std::string_view text) {
    std::vector<std::string> out;
    const auto table = WingetTable::parse(text);
    if (!table) {
        return out;
    }
    for (const auto& row : table->rows()) {
        if (!row.empty() && !row[0].empty()) {
            out.push_back(row[0]);
        }
    }
    return out;
}

std::vector<std::string> WingetOutput::source_names(std::string_view text) {
    std::vector<std::string> out;
    const auto table = WingetTable::parse(text);
    if (!table) {
        return out;
    }
    for (const auto& row : table->rows()) {
        if (!row.empty() && !row[0].empty()) {
            out.push_back(row[0]);
        }
    }
    return out;
}

std::optional<LocalStamp> WingetOutput::source_updated(std::string_view text) {
    static const std::regex kStamp{R"((\d{4})-(\d{2})-(\d{2})[ T](\d{2}):(\d{2}):(\d{2}))"};
    const auto table = WingetTable::parse(text);
    if (!table) {
        return std::nullopt;
    }
    const std::vector<std::string>* chosen = nullptr;
    for (const auto& row : table->rows()) {
        if (row.size() >= 2 && WingetStrings::is(row[0], WingetStrings::Text::UpdatedRow)) {
            chosen = &row;
        }
    }
    if (chosen == nullptr) {
        for (const auto& row : table->rows()) {
            if (row.size() >= 2 && std::regex_search(row[1], kStamp)) {
                chosen = &row;
            }
        }
    }
    std::smatch m;
    if (chosen == nullptr || !std::regex_search((*chosen)[1], m, kStamp)) {
        return std::nullopt;
    }
    LocalStamp s;
    s.year = std::stoi(m[1]);
    s.month = std::stoi(m[2]);
    s.day = std::stoi(m[3]);
    s.hour = std::stoi(m[4]);
    s.minute = std::stoi(m[5]);
    s.second = std::stoi(m[6]);
    if (s.year < 1971) {
        return std::nullopt;
    }
    return s;
}

std::optional<FoundLine> WingetOutput::found(std::string_view text, std::string_view id) {
    const std::string tag = "[" + lower(id) + "]";
    for (const auto& raw : WingetTable::lines(text)) {
        const std::string line = WingetTable::trim(raw);
        const auto at = lower(line).find(tag);
        if (at == std::string::npos || at == 0) {
            continue;
        }
        FoundLine f;
        const auto space = line.find(' ');
        if (space != std::string::npos && space + 1 < at) {
            f.name = WingetTable::trim(line.substr(space + 1, at - space - 1));
        }
        const std::string rest = WingetTable::trim(line.substr(at + tag.size()));
        const auto last_space = rest.rfind(' ');
        if (!rest.empty() && last_space != std::string::npos) {
            f.version = rest.substr(last_space + 1);
        }
        return f;
    }
    return std::nullopt;
}

std::optional<int> WingetOutput::installer_exit_code(std::string_view text) {
    if (const auto code = WingetStrings::number_after(text, WingetStrings::Text::InstallerFailed)) {
        return code;
    }
    static const std::regex kCode{R"(exit code:\s*(-?\d+))", std::regex::icase};
    const std::string s{text};
    std::smatch m;
    if (std::regex_search(s, m, kCode)) {
        try {
            return static_cast<int>(std::stoll(m[1]));
        } catch (const std::exception&) {
            return std::nullopt;
        }
    }
    return std::nullopt;
}

}
