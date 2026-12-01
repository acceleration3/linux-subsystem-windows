#include "lsw/agent/pkg/self_guard.hpp"

#include <algorithm>
#include <cctype>
#include <string>

namespace lsw::agent::pkg {

namespace {

std::string lower(std::string_view s) {
    std::string out{s};
    std::transform(out.begin(), out.end(), out.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool has_word(const std::string& text, std::string_view word) {
    std::size_t at = 0;
    while ((at = text.find(word, at)) != std::string::npos) {
        const bool left = at == 0 || std::isalnum(static_cast<unsigned char>(text[at - 1])) == 0;
        const std::size_t end = at + word.size();
        const bool right =
            end >= text.size() || std::isalnum(static_cast<unsigned char>(text[end])) == 0;
        if (left && right) {
            return true;
        }
        at = end;
    }
    return false;
}

bool mentions(std::string_view field) {
    const std::string text = lower(field);
    return has_word(text, "lsw") || text.find("accel-virt") != std::string::npos ||
           text.find("accelvirt") != std::string::npos ||
           text.find("linux subsystem for windows") != std::string::npos;
}

}

bool SelfGuard::is_own(std::string_view id, std::string_view name, std::string_view publisher) {
    return mentions(id) || mentions(name) || mentions(publisher);
}

}
