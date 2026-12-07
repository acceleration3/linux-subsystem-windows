#pragma once

#include <cstdint>
#include <future>
#include <thread>

namespace lsw::agent::win {
// boot_display: keeps the Microsoft Basic Display Driver's monitor (the boot framebuffer) off
// while another monitor is on, checked at start and after every display change.
class BasicDisplayGuard {
public:
    BasicDisplayGuard();
    ~BasicDisplayGuard();

    BasicDisplayGuard(const BasicDisplayGuard&) = delete;
    BasicDisplayGuard& operator=(const BasicDisplayGuard&) = delete;

private:
    static long long __stdcall window_proc(void* hwnd, unsigned message, std::uintptr_t wparam,
                                           std::intptr_t lparam);

    void run(std::promise<void> ready);
    void check();
    void check_in(unsigned long long ms);

    void* hwnd_ = nullptr;
    unsigned long long last_applied_ = 0;
    unsigned long long retry_ms_ = 0;
    std::thread thread_;
};

}  // namespace lsw::agent::win
