#include "lsw/agent/win/basic_display_guard.hpp"

#include "lsw/agent/log.hpp"
#include "lsw/agent/system/basic_display_plan.hpp"
#include "lsw/agent/win/display_config.hpp"
#include "lsw/agent/win/error_text.hpp"

// clang-format off
#include <windows.h>
// clang-format on

#include <algorithm>
#include <string>
#include <utility>
#include <vector>

namespace lsw::agent::win {

namespace {
constexpr const wchar_t kClassName[] = L"LswBasicDisplayGuard";
constexpr UINT_PTR kCheckTimer = 1;
// A display change comes in bursts; the check waits for it to settle.
constexpr ULONGLONG kSettleMs = 1000;
// Should Windows bring the monitor back at once, the guard does not fight it in a tight loop.
constexpr ULONGLONG kLeastApartMs = 10000;
constexpr ULONGLONG kFirstRetryMs = 5000;
constexpr ULONGLONG kLastRetryMs = 300000;

std::vector<system::BasicDisplayPlan::Path> facts_of(const DisplayConfig& config) {
    std::vector<system::BasicDisplayPlan::Path> facts;
    for (std::size_t path = 0; path < config.paths().size(); ++path) {
        system::BasicDisplayPlan::Path fact;
        fact.basic_display = config.basic_display(path);
        if (const auto rect = config.source_rect(path)) {
            fact.x = rect->x;
            fact.y = rect->y;
        }
        facts.push_back(fact);
    }
    return facts;
}

std::wstring names_of(const DisplayConfig& config, const std::vector<std::size_t>& paths) {
    std::wstring names;
    for (const std::size_t path : paths) {
        names += (names.empty() ? L"" : L", ") + config.gdi_name(path);
    }
    return names;
}

}  // namespace

BasicDisplayGuard::BasicDisplayGuard() {
    std::promise<void> ready;
    auto started = ready.get_future();
    thread_ = std::thread{[this, p = std::move(ready)]() mutable { run(std::move(p)); }};
    started.wait();
}

BasicDisplayGuard::~BasicDisplayGuard() {
    if (hwnd_ != nullptr) {
        ::PostMessageW(static_cast<HWND>(hwnd_), WM_CLOSE, 0, 0);
    }
    if (thread_.joinable()) {
        thread_.join();
    }
}

long long __stdcall BasicDisplayGuard::window_proc(void* hwnd, unsigned message,
                                                   std::uintptr_t wparam, std::intptr_t lparam) {
    const auto window = static_cast<HWND>(hwnd);
    auto* self = reinterpret_cast<BasicDisplayGuard*>(::GetWindowLongPtrW(window, GWLP_USERDATA));
    switch (message) {
    case WM_DISPLAYCHANGE:
        if (self != nullptr) {
            self->retry_ms_ = 0;
            self->check_in(kSettleMs);
        }
        return 0;
    case WM_TIMER:
        if (self != nullptr && wparam == kCheckTimer) {
            ::KillTimer(window, kCheckTimer);
            self->check();
        }
        return 0;
    case WM_CLOSE:
        ::DestroyWindow(window);
        return 0;
    case WM_DESTROY:
        ::PostQuitMessage(0);
        return 0;
    default:
        return ::DefWindowProcW(window, message, wparam, lparam);
    }
}

void BasicDisplayGuard::run(std::promise<void> ready) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = reinterpret_cast<WNDPROC>(&BasicDisplayGuard::window_proc);
    wc.hInstance = ::GetModuleHandleW(nullptr);
    wc.lpszClassName = kClassName;
    ::RegisterClassExW(&wc);
    // A hidden top-level window: WM_DISPLAYCHANGE is broadcast, and message-only windows do not
    // hear broadcasts.
    const HWND window = ::CreateWindowExW(WS_EX_TOOLWINDOW, kClassName, L"", WS_POPUP, 0, 0, 0, 0,
                                          nullptr, nullptr, wc.hInstance, nullptr);
    if (window == nullptr) {
        LSW_AGENT_WARN("boot display: no window to hear display changes: {}; the Basic Display "
                       "monitor is left as Windows sets it",
                       ErrorText::last_error());
        ready.set_value();
        return;
    }
    ::SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
    hwnd_ = window;
    ready.set_value();
    check();
    MSG msg;
    while (::GetMessageW(&msg, nullptr, 0, 0) > 0) {
        ::DispatchMessageW(&msg);
    }
    hwnd_ = nullptr;
}

void BasicDisplayGuard::check_in(unsigned long long ms) {
    const ULONGLONG now = ::GetTickCount64();
    const ULONGLONG allowed = last_applied_ == 0 ? now : last_applied_ + kLeastApartMs;
    const ULONGLONG wait = std::max<ULONGLONG>(ms, allowed > now ? allowed - now : 0);
    ::SetTimer(static_cast<HWND>(hwnd_), kCheckTimer, static_cast<UINT>(wait), nullptr);
}

void BasicDisplayGuard::check() {
    const DisplayConfig config = DisplayConfig::active();
    const auto plan = system::BasicDisplayPlan::without_basic(facts_of(config));
    if (!plan) {
        retry_ms_ = 0;
        return;
    }
    std::vector<std::size_t> dropped;
    for (std::size_t path = 0; path < config.paths().size(); ++path) {
        if (std::find(plan->keep.begin(), plan->keep.end(), path) == plan->keep.end()) {
            dropped.push_back(path);
        }
    }
    LSW_AGENT_INFO("boot display: turning off the Basic Display Driver's monitor {} ({}), "
                   "keeping {} moved by {},{}",
                   names_of(config, dropped), config.adapter_path(dropped.front()),
                   names_of(config, plan->keep), plan->shift_x, plan->shift_y);
    last_applied_ = ::GetTickCount64();
    const long applied = config.apply(*plan);
    if (applied == ERROR_SUCCESS) {
        retry_ms_ = 0;
        return;
    }
    retry_ms_ = retry_ms_ == 0 ? kFirstRetryMs : std::min(retry_ms_ * 2, kLastRetryMs);
    LSW_AGENT_WARN("boot display: Windows refused the configuration: {}; trying again in {} s",
                   ErrorText::win32(static_cast<unsigned long>(applied)), retry_ms_ / 1000);
    check_in(retry_ms_);
}

}  // namespace lsw::agent::win
