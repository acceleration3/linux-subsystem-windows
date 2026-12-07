#include "lsw/agent/win/key_strokes.hpp"

namespace lsw::agent::win {

namespace {
constexpr char32_t kReplacement = 0xFFFD;

char32_t next_code_point(std::string_view text, std::size_t& at) {
    const auto lead = static_cast<unsigned char>(text[at]);
    std::size_t length = 0;
    char32_t point = 0;
    char32_t least = 0;
    if (lead < 0x80) {
        ++at;
        return lead;
    }
    if ((lead & 0xE0) == 0xC0) {
        length = 2;
        point = lead & 0x1F;
        least = 0x80;
    } else if ((lead & 0xF0) == 0xE0) {
        length = 3;
        point = lead & 0x0F;
        least = 0x800;
    } else if ((lead & 0xF8) == 0xF0) {
        length = 4;
        point = lead & 0x07;
        least = 0x10000;
    } else {
        ++at;
        return kReplacement;
    }
    if (text.size() - at < length) {
        ++at;
        return kReplacement;
    }
    for (std::size_t i = 1; i < length; ++i) {
        const auto next = static_cast<unsigned char>(text[at + i]);
        if ((next & 0xC0) != 0x80) {
            ++at;
            return kReplacement;
        }
        point = (point << 6) | (next & 0x3F);
    }
    if (point < least || point > 0x10FFFF || (point >= 0xD800 && point <= 0xDFFF)) {
        ++at;
        return kReplacement;
    }
    at += length;
    return point;
}

KeyStrokes::Character key(std::uint16_t virtual_key) {
    return {{virtual_key, 0, false}, {virtual_key, 0, true}};
}

void add_unit(KeyStrokes::Character& character, char32_t unit) {
    const auto value = static_cast<std::uint16_t>(unit);
    character.push_back({0, value, false});
    character.push_back({0, value, true});
}

KeyStrokes::Character units(char32_t point) {
    KeyStrokes::Character character;
    if (point < 0x10000) {
        add_unit(character, point);
        return character;
    }
    const char32_t offset = point - 0x10000;
    add_unit(character, 0xD800 + (offset >> 10));
    add_unit(character, 0xDC00 + (offset & 0x3FF));
    return character;
}

}  // namespace

std::vector<KeyStrokes::Character> KeyStrokes::of(std::string_view utf8) {
    std::vector<Character> characters;
    for (std::size_t at = 0; at < utf8.size();) {
        switch (utf8[at]) {
        case '\r':
            at += utf8.substr(at, 2) == "\r\n" ? 2U : 1U;
            characters.push_back(key(kReturn));
            break;
        case '\n':
            ++at;
            characters.push_back(key(kReturn));
            break;
        case '\t':
            ++at;
            characters.push_back(key(kTab));
            break;
        default:
            characters.push_back(units(next_code_point(utf8, at)));
            break;
        }
    }
    return characters;
}

}  // namespace lsw::agent::win
