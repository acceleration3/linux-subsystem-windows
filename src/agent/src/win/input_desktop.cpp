#include "lsw/agent/win/input_desktop.hpp"

#include "lsw/agent/util/text_encoding.hpp"
#include "lsw/agent/win/unique_handle.hpp"

// clang-format off
#include <windows.h>
// clang-format on

namespace lsw::agent::win {

std::string InputDesktop::name() {
    const UniqueDesktop desktop{::OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS)};
    if (!desktop) {
        // Only SYSTEM may open the secure desktop, which UAC prompts and the lock screen use.
        return ::GetLastError() == ERROR_ACCESS_DENIED ? "Winlogon" : "";
    }
    wchar_t name[256] = {};
    DWORD needed = 0;
    if (::GetUserObjectInformationW(desktop.get(), UOI_NAME, name, sizeof(name), &needed) ==
        FALSE) {
        return {};
    }
    return util::TextEncoding::to_utf8(name);
}

}  // namespace lsw::agent::win
