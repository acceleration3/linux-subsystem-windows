#pragma once

#include "lsw/agent/win/unique_handle.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>

namespace lsw::agent::win {
class RunAs;
}

namespace lsw::agent::pkg {
// Stops one running process tree from another thread.
class CancelSignal {
public:
    CancelSignal();

    void raise();
    [[nodiscard]] bool raised() const;
    [[nodiscard]] HANDLE handle() const noexcept { return event_.get(); }

private:
    win::UniqueHandle event_;
};

struct RunResult {
    bool ran = false;
    bool cancelled = false;
    int exit_code = 0;
    std::string output;
    std::string error;
};

// Runs winget.exe (or any console program) as the logged-on user: captured through pipes for the
// read calls, or through a pseudo console for jobs so that winget draws its progress. Every
// process tree lives in a job object that dies with the agent.
class WingetRunner {
public:
    WingetRunner() = delete;

    static constexpr unsigned long kReadTimeoutMs = 5UL * 60UL * 1000UL;

    [[nodiscard]] static std::optional<std::wstring> locate(const win::RunAs& as);

    [[nodiscard]] static RunResult capture(const win::RunAs& as, const std::wstring& command_line,
                                           unsigned long timeout_ms = kReadTimeoutMs);

    using Sink = std::function<void(std::string_view bytes)>;

    [[nodiscard]] static RunResult stream(const win::RunAs& as, const std::wstring& command_line,
                                          const Sink& sink, const CancelSignal& cancel,
                                          bool pseudo_console,
                                          unsigned long timeout_ms = 0xFFFFFFFFUL);

private:
    [[nodiscard]] static RunResult capture_once(const win::RunAs& as,
                                                const std::wstring& command_line,
                                                unsigned long timeout_ms);
};

}
