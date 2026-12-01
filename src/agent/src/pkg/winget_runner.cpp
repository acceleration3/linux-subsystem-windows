#include "lsw/agent/pkg/winget_runner.hpp"

#include "lsw/agent/log.hpp"
#include "lsw/agent/win/error_text.hpp"
#include "lsw/agent/win/process.hpp"
#include "lsw/agent/win/run_as.hpp"

// clang-format off
#include <windows.h>
// clang-format on

#include <mutex>
#include <thread>
#include <vector>

namespace lsw::agent::pkg {

namespace {

constexpr SHORT kConsoleColumns = 200;
constexpr SHORT kConsoleRows = 50;
constexpr DWORD kChunk = 8192;
constexpr DWORD kExitWaitMs = 5000;
constexpr int kAttempts = 3;
constexpr DWORD kRetryDelayMs = 700;
constexpr int kInternalError = static_cast<int>(0x8A150001U);

win::UniqueHandle make_job() {
    win::UniqueHandle job{::CreateJobObjectW(nullptr, nullptr)};
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        ::SetInformationJobObject(job.get(), JobObjectExtendedLimitInformation, &limits,
                                  sizeof(limits));
    }
    return job;
}

void drain(HANDLE pipe, const WingetRunner::Sink& sink) {
    std::vector<char> buffer(kChunk);
    for (;;) {
        DWORD got = 0;
        if (::ReadFile(pipe, buffer.data(), kChunk, &got, nullptr) == FALSE || got == 0) {
            return;
        }
        sink(std::string_view{buffer.data(), got});
    }
}

struct PseudoConsole {
    HPCON handle = nullptr;
    ~PseudoConsole() { close(); }
    void close() {
        if (handle != nullptr) {
            ::ClosePseudoConsole(handle);
            handle = nullptr;
        }
    }
};

}

CancelSignal::CancelSignal() : event_(::CreateEventW(nullptr, TRUE, FALSE, nullptr)) {}

void CancelSignal::raise() {
    ::SetEvent(event_.get());
}

bool CancelSignal::raised() const {
    return ::WaitForSingleObject(event_.get(), 0) == WAIT_OBJECT_0;
}

std::optional<std::wstring> WingetRunner::locate(const win::RunAs& as) {
    const std::wstring alias = as.expand(L"%LOCALAPPDATA%\\Microsoft\\WindowsApps\\winget.exe");
    if (alias.find(L'%') == std::wstring::npos &&
        ::GetFileAttributesW(alias.c_str()) != INVALID_FILE_ATTRIBUTES) {
        return alias;
    }
    return std::nullopt;
}

RunResult WingetRunner::capture(const win::RunAs& as, const std::wstring& command_line,
                                unsigned long timeout_ms) {
    RunResult r = capture_once(as, command_line, timeout_ms);
    for (int attempt = 1; attempt < kAttempts && r.ran && r.exit_code == kInternalError; ++attempt) {
        // Two winget processes that both find the source due for its update collide; the
        // second one fails with an internal error and works once the first is done.
        LSW_AGENT_DEBUG("pkg: winget failed with an internal error; trying again");
        ::Sleep(kRetryDelayMs * static_cast<DWORD>(attempt));
        r = capture_once(as, command_line, timeout_ms);
    }
    return r;
}

RunResult WingetRunner::capture_once(const win::RunAs& as, const std::wstring& command_line,
                                     unsigned long timeout_ms) {
    std::string output;
    std::mutex mu;
    const CancelSignal never;
    RunResult r = stream(
        as, command_line,
        [&](std::string_view bytes) {
            const std::lock_guard lock(mu);
            output.append(bytes);
        },
        never, false, timeout_ms);
    r.output = std::move(output);
    return r;
}

RunResult WingetRunner::stream(const win::RunAs& as, const std::wstring& command_line,
                               const Sink& sink, const CancelSignal& cancel, bool pseudo_console,
                               unsigned long timeout_ms, const ProcessStop& stop) {
    RunResult result;
    SECURITY_ATTRIBUTES inherit{};
    inherit.nLength = sizeof(inherit);
    inherit.bInheritHandle = pseudo_console ? FALSE : TRUE;

    win::UniqueHandle out_read;
    win::UniqueHandle out_write;
    win::UniqueHandle in_read;
    win::UniqueHandle in_write;
    if (::CreatePipe(out_read.put(), out_write.put(), &inherit, 0) == FALSE ||
        ::CreatePipe(in_read.put(), in_write.put(), &inherit, 0) == FALSE) {
        result.error = "CreatePipe failed: " + win::ErrorText::last_error();
        return result;
    }
    ::SetHandleInformation(out_read.get(), HANDLE_FLAG_INHERIT, 0);
    ::SetHandleInformation(in_write.get(), HANDLE_FLAG_INHERIT, 0);

    PseudoConsole console;
    win::SpawnOptions options;
    options.command_line = command_line;
    options.creation_flags = CREATE_SUSPENDED | CREATE_UNICODE_ENVIRONMENT;
    if (pseudo_console) {
        const HRESULT hr = ::CreatePseudoConsole(COORD{kConsoleColumns, kConsoleRows},
                                                 in_read.get(), out_write.get(), 0,
                                                 &console.handle);
        if (FAILED(hr)) {
            LSW_AGENT_WARN("pkg: no pseudo console (hr={}); winget runs without progress",
                           static_cast<long>(hr));
            console.handle = nullptr;
            pseudo_console = false;
        } else {
            options.pseudo_console = console.handle;
        }
    }
    if (!pseudo_console) {
        options.creation_flags |= CREATE_NO_WINDOW;
        options.hide_window = true;
        options.inherit_handles = true;
        options.std_input = in_read.get();
        options.std_output = out_write.get();
        options.std_error = out_write.get();
    }
    try {
        as.apply(options);
    } catch (const std::exception& e) {
        result.error = std::string{"cannot run as "} + as.describe() + ": " + e.what();
        return result;
    }
    DWORD error = 0;
    auto spawned = win::Process::spawn(options, &error);
    if (!spawned) {
        result.error = "CreateProcess as " + as.describe() + " failed: " + win::ErrorText::win32(error);
        return result;
    }
    const win::UniqueHandle job = make_job();
    if (job) {
        ::AssignProcessToJobObject(job.get(), spawned->process.get());
    }
    ::ResumeThread(spawned->thread.get());
    in_read.reset();
    if (!pseudo_console) {
        out_write.reset();
    }
    result.ran = true;
    LSW_AGENT_DEBUG("pkg: pid={} as {}: {}", spawned->pid, as.describe(), command_line);

    std::thread reader{[&] { drain(out_read.get(), sink); }};

    const HANDLE waits[2] = {spawned->process.get(), cancel.handle()};
    DWORD woke = ::WaitForMultipleObjects(2, waits, FALSE, timeout_ms);
    if (woke == WAIT_OBJECT_0 + 1 && !stop.line.empty()) {
        result.cancelled = true;
        DWORD wrote = 0;
        ::WriteFile(in_write.get(), stop.line.data(), static_cast<DWORD>(stop.line.size()), &wrote,
                    nullptr);
        if (::WaitForSingleObject(spawned->process.get(), stop.grace_ms) == WAIT_OBJECT_0) {
            woke = WAIT_OBJECT_0;
        } else {
            LSW_AGENT_WARN("pkg: pid={} did not stop within {} ms of being asked; ending it",
                           spawned->pid, stop.grace_ms);
        }
    }
    if (woke != WAIT_OBJECT_0) {
        result.cancelled = result.cancelled || woke == WAIT_OBJECT_0 + 1;
        if (woke == WAIT_TIMEOUT) {
            result.error = "timed out after " + std::to_string(timeout_ms / 1000) + " s";
        }
        if (job) {
            ::TerminateJobObject(job.get(), 1);
        } else {
            ::TerminateProcess(spawned->process.get(), 1);
        }
        ::WaitForSingleObject(spawned->process.get(), kExitWaitMs);
    }
    DWORD code = 0;
    ::GetExitCodeProcess(spawned->process.get(), &code);
    result.exit_code = static_cast<int>(code);

    console.close();
    out_write.reset();
    in_write.reset();
    reader.join();
    return result;
}

}
