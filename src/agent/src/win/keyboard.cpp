#include "lsw/agent/win/keyboard.hpp"

#include "lsw/agent/log.hpp"
#include "lsw/agent/win/error_text.hpp"
#include "lsw/agent/win/input_desktop.hpp"

// clang-format off
#include <windows.h>
// clang-format on

#include <stdexcept>
#include <string>

namespace lsw::agent::win {

namespace {
INPUT input_of(const KeyStrokes::Event& event) {
    INPUT input{};
    input.type = INPUT_KEYBOARD;
    if (event.virtual_key != 0) {
        input.ki.wVk = event.virtual_key;
        input.ki.wScan = static_cast<WORD>(::MapVirtualKeyW(event.virtual_key, MAPVK_VK_TO_VSC));
    } else {
        input.ki.wScan = event.unit;
        input.ki.dwFlags = KEYEVENTF_UNICODE;
    }
    if (event.release) {
        input.ki.dwFlags |= KEYEVENTF_KEYUP;
    }
    return input;
}

}  // namespace

std::size_t Keyboard::type(const std::vector<KeyStrokes::Character>& characters,
                           std::chrono::milliseconds delay) {
    const std::string desktop = InputDesktop::name();
    if (desktop != InputDesktop::kUser) {
        throw std::runtime_error("the input desktop is " +
                                 (desktop.empty() ? std::string{"unknown"} : desktop) +
                                 ", not the user's");
    }
    std::vector<INPUT> inputs;
    std::size_t sent = 0;
    for (const KeyStrokes::Character& character : characters) {
        if (sent != 0 && delay.count() > 0) {
            ::Sleep(static_cast<DWORD>(delay.count()));
        }
        inputs.clear();
        for (const KeyStrokes::Event& event : character) {
            inputs.push_back(input_of(event));
        }
        const UINT taken =
            ::SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
        if (taken != inputs.size()) {
            const std::string why = ErrorText::last_error();
            LSW_AGENT_WARN("type_text: Windows refused character {} of {}: {}", sent + 1,
                           characters.size(), why);
            throw std::runtime_error("Windows refused the input after " + std::to_string(sent) +
                                     " of " + std::to_string(characters.size()) +
                                     " characters: " + why);
        }
        ++sent;
    }
    return sent;
}

}  // namespace lsw::agent::win
