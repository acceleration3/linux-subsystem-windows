#pragma once

#include "lsw/agent/win/key_strokes.hpp"

#include <chrono>
#include <cstddef>
#include <vector>

namespace lsw::agent::win {
class Keyboard {
public:
    Keyboard() = delete;

    // Types the characters into whatever has the keyboard focus, `delay` apart; returns how many
    // went out. Throws std::runtime_error when the input desktop is not the user's or Windows
    // refuses a character.
    [[nodiscard]] static std::size_t type(const std::vector<KeyStrokes::Character>& characters,
                                          std::chrono::milliseconds delay);
};

}  // namespace lsw::agent::win
