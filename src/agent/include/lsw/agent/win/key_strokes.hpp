#pragma once

#include <cstdint>
#include <string_view>
#include <vector>

namespace lsw::agent::win {
// type_text's keys: each character of UTF-8 text as the key events SendInput takes. A character is
// typed as its UTF-16 units (KEYEVENTF_UNICODE); a line break is Return and a tab is Tab, the keys
// an application that reads keys rather than characters expects.
class KeyStrokes {
public:
    struct Event {
        std::uint16_t virtual_key = 0;
        std::uint16_t unit = 0;
        bool release = false;

        [[nodiscard]] bool operator==(const Event&) const noexcept = default;
    };

    // Sent in one SendInput call, so the two halves of a surrogate pair arrive together.
    using Character = std::vector<Event>;

    static constexpr std::uint16_t kReturn = 0x0D;
    static constexpr std::uint16_t kTab = 0x09;

    KeyStrokes() = delete;

    // Bytes that are not UTF-8 are typed as U+FFFD.
    [[nodiscard]] static std::vector<Character> of(std::string_view utf8);
};

}  // namespace lsw::agent::win
