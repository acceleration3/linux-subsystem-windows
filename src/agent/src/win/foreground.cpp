#include "lsw/agent/win/foreground.hpp"

#include "lsw/agent/log.hpp"
#include "lsw/agent/win/error_text.hpp"

// clang-format off
#include <windows.h>
// clang-format on

#include <array>
#include <mutex>

namespace lsw::agent::win {

namespace {
constexpr const wchar_t kClassName[] = L"LswForegroundKey";
// Unassigned virtual keys, which no application acts on; remotewin's guest takes its hotkey from
// 0xB9 down.
constexpr std::array<UINT, 9> kHotkeys{0x97, 0x98, 0x99, 0x9A, 0x9B, 0x9C, 0x9D, 0x9E, 0x9F};
constexpr int kHotkeyId = 0x4C53;
constexpr ULONGLONG kHotkeyWaitMs = 1000;
constexpr ULONGLONG kSettleMs = 500;
constexpr DWORD kStepMs = 10;

bool in_front(HWND hwnd) {
    const HWND front = ::GetForegroundWindow();
    return front != nullptr && (front == hwnd || ::GetAncestor(front, GA_ROOTOWNER) == hwnd);
}

bool settles_in_front(HWND hwnd) {
    const ULONGLONG deadline = ::GetTickCount64() + kSettleMs;
    while (!in_front(hwnd)) {
        if (::GetTickCount64() >= deadline) {
            return false;
        }
        ::Sleep(kStepMs);
    }
    return true;
}

void press(UINT key) {
    std::array<INPUT, 2> inputs{};
    for (INPUT& input : inputs) {
        input.type = INPUT_KEYBOARD;
        input.ki.wVk = static_cast<WORD>(key);
    }
    inputs[1].ki.dwFlags = KEYEVENTF_KEYUP;
    ::SendInput(static_cast<UINT>(inputs.size()), inputs.data(), sizeof(INPUT));
}

// Windows gives the foreground only to the process that received the last input event; a hotkey
// this thread registered and then pressed is one.
bool receive_hotkey() {
    static std::once_flag registered;
    std::call_once(registered, [] {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &::DefWindowProcW;
        wc.hInstance = ::GetModuleHandleW(nullptr);
        wc.lpszClassName = kClassName;
        ::RegisterClassExW(&wc);
    });
    const HWND window = ::CreateWindowExW(0, kClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr,
                                          nullptr, ::GetModuleHandleW(nullptr), nullptr);
    if (window == nullptr) {
        LSW_AGENT_WARN("foreground: no hotkey window: {}", ErrorText::last_error());
        return false;
    }
    UINT key = 0;
    for (const UINT candidate : kHotkeys) {
        if (::RegisterHotKey(window, kHotkeyId, MOD_NOREPEAT, candidate) != FALSE) {
            key = candidate;
            break;
        }
    }
    bool heard = false;
    if (key == 0) {
        LSW_AGENT_WARN("foreground: no free hotkey: {}", ErrorText::last_error());
    } else {
        press(key);
        const ULONGLONG deadline = ::GetTickCount64() + kHotkeyWaitMs;
        MSG msg;
        while (!heard && ::GetTickCount64() < deadline) {
            if (::PeekMessageW(&msg, window, WM_HOTKEY, WM_HOTKEY, PM_REMOVE) != FALSE) {
                heard = msg.wParam == kHotkeyId;
            } else {
                ::MsgWaitForMultipleObjects(0, nullptr, FALSE, kStepMs, QS_HOTKEY);
            }
        }
        ::UnregisterHotKey(window, kHotkeyId);
    }
    ::DestroyWindow(window);
    return heard;
}

}  // namespace

bool Foreground::bring(std::uintptr_t hwnd_raw) {
    auto* hwnd = reinterpret_cast<HWND>(hwnd_raw);
    if (in_front(hwnd)) {
        return true;
    }
    if (::SetForegroundWindow(hwnd) != FALSE && settles_in_front(hwnd)) {
        return true;
    }
    if (!receive_hotkey()) {
        LSW_AGENT_WARN("foreground: the hotkey did not arrive (the input desktop may be another)");
        return false;
    }
    ::SetForegroundWindow(hwnd);
    return settles_in_front(hwnd);
}

std::uintptr_t Foreground::current() {
    return reinterpret_cast<std::uintptr_t>(::GetForegroundWindow());
}

}  // namespace lsw::agent::win
