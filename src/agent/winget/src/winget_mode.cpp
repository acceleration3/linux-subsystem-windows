#include "lsw/winget/mode.hpp"

#include "deployment.hpp"
#include "lsw/winget/records.hpp"
#include "lsw/winget/request.hpp"

#include <objbase.h>

#include <cstdio>
#include <mutex>
#include <thread>

namespace lsw::winget {

void CancelSource::request() {
    requested_ = true;
    const std::lock_guard lock{mutex_};
    if (current_) {
        current_->Cancel();
    }
}

void CancelSource::attach(ComPtr<IAsyncInfoAbi> operation) {
    const std::lock_guard lock{mutex_};
    current_ = std::move(operation);
    if (current_ && requested_) {
        current_->Cancel();
    }
}

void CancelSource::detach() {
    const std::lock_guard lock{mutex_};
    current_.Reset();
}

namespace {

constexpr int kDone = WingetMode::kDone;
constexpr int kFailed = WingetMode::kFailed;
constexpr int kUsage = WingetMode::kUsage;
constexpr int kUnavailable = WingetMode::kUnavailable;
constexpr int kCancelled = WingetMode::kCancelled;

// stdout, one JSON object per line, from the main thread and the server's callback threads. The
// agent is a GUI-subsystem exe, so this writes the handle it was given, not the CRT's stdout.
class Output {
public:
    Output() : handle_{::GetStdHandle(STD_OUTPUT_HANDLE)} {}

    void line(const std::string& text) {
        const std::lock_guard lock{mutex_};
        write(text + "\n");
    }

    void text(const std::string& text) {
        const std::lock_guard lock{mutex_};
        write(text);
    }

private:
    void write(const std::string& bytes) {
        if (handle_ == nullptr || handle_ == INVALID_HANDLE_VALUE) {
            return;
        }
        std::size_t done = 0;
        while (done < bytes.size()) {
            DWORD wrote = 0;
            if (::WriteFile(handle_, bytes.data() + done, static_cast<DWORD>(bytes.size() - done), &wrote,
                            nullptr) == FALSE ||
                wrote == 0) {
                return;
            }
            done += wrote;
        }
    }

    HANDLE handle_;
    std::mutex mutex_;
};

CancelSource* g_cancel = nullptr;

BOOL WINAPI on_console_signal(DWORD) {
    if (g_cancel != nullptr) {
        g_cancel->request();
    }
    return TRUE;
}

// Cancels when stdin closes or says "cancel". Only when asked: a caller that gives no stdin would
// otherwise cancel every run at once.
void watch_stdin(CancelSource& cancel) {
    std::thread{[&cancel] {
        HANDLE in = ::GetStdHandle(STD_INPUT_HANDLE);
        std::string pending;
        char buffer[256];
        DWORD n = 0;
        while (::ReadFile(in, buffer, sizeof buffer, &n, nullptr) && n > 0) {
            pending.append(buffer, n);
            for (auto eol = pending.find('\n'); eol != std::string::npos; eol = pending.find('\n')) {
                if (RequestParser::is_cancel_line(std::string_view{pending}.substr(0, eol))) {
                    cancel.request();
                }
                pending.erase(0, eol + 1);
            }
        }
        cancel.request();
    }}.detach();
}

std::vector<std::string> utf8_args(const std::vector<std::wstring>& args) {
    std::vector<std::string> out;
    out.reserve(args.size());
    for (const auto& a : args) {
        out.push_back(HString::to_utf8(a));
    }
    return out;
}

// The winmd next to this exe; see WingetMode::kMetadataFile.
bool metadata_present() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD n = ::GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
        if (n == 0) {
            return false;
        }
        if (n < path.size()) {
            path.resize(n);
            break;
        }
        path.resize(path.size() * 2);
    }
    const auto slash = path.find_last_of(L"\\/");
    path = (slash == std::wstring::npos ? std::wstring{} : path.substr(0, slash + 1)) + WingetMode::kMetadataFile;
    return ::GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

class Runner {
public:
    Runner(Output& out, CancelSource& cancel) : out_{out}, cancel_{cancel} {}

    int run(const Request& request) {
        auto deployment = Deployment::activate();
        out_.line(Records::hello(deployment.version(), "out-of-proc"));
        switch (request.verb) {
        case Verb::Probe:
            return kDone;
        case Verb::Find:
            return find(deployment, request);
        case Verb::Show:
            return show(deployment, request);
        case Verb::List:
            return list(deployment, request);
        case Verb::Install:
        case Verb::Upgrade:
        case Verb::Uninstall:
            return change(deployment, request);
        }
        return kUsage;
    }

private:
    int find(const Deployment& d, const Request& request) {
        auto catalog = d.connect(request.source, abi::CompositeSearchBehavior::RemotePackagesFromAllCatalogs, Scope::Any);
        const auto found = d.find(catalog.Get(), request);
        for (std::size_t i = 0; i < found.packages.size(); ++i) {
            auto record = Deployment::describe(found.packages[i].Get(), request.versions);
            record.match = found.matches[i];
            out_.line(Records::package(record));
        }
        out_.line(Records::done(found.packages.size(), found.truncated));
        return kDone;
    }

    int show(const Deployment& d, const Request& request) {
        auto catalog = d.connect(request.source, abi::CompositeSearchBehavior::RemotePackagesFromAllCatalogs, Scope::Any);
        const auto found = d.find(catalog.Get(), request);
        if (found.packages.empty()) {
            out_.line(Records::error("find", static_cast<std::int32_t>(0x8A150014U),
                                     "no package found with id '" + request.id + "'"));
            return kFailed;
        }
        out_.line(Records::package(d.details(found.packages.front().Get(), request.versions)));
        out_.line(Records::done(1, found.packages.size() > 1));
        return kDone;
    }

    int list(const Deployment& d, const Request& request) {
        auto catalog = d.connect(request.source, abi::CompositeSearchBehavior::LocalCatalogs, request.scope);
        const auto found = d.find(catalog.Get(), request);
        std::size_t count = 0;
        for (const auto& package : found.packages) {
            const auto record = Deployment::describe(package.Get(), false);
            if (request.upgrades_only && !record.update_available) {
                continue;
            }
            out_.line(Records::package(record));
            ++count;
        }
        out_.line(Records::done(count, found.truncated));
        return kDone;
    }

    int change(const Deployment& d, const Request& request) {
        const bool removing = request.verb == Verb::Uninstall;
        auto catalog = d.connect(request.source,
                                 removing ? abi::CompositeSearchBehavior::LocalCatalogs
                                          : abi::CompositeSearchBehavior::RemotePackagesFromAllCatalogs,
                                 removing ? request.scope : Scope::Any);
        const auto found = d.find(catalog.Get(), request);
        if (found.packages.size() != 1) {
            const bool none = found.packages.empty();
            // winget.exe's own codes, so the agent reads both the same way.
            out_.line(Records::error("find", static_cast<std::int32_t>(none ? 0x8A150014U : 0x8A150016U),
                                     none ? "no package found with id '" + request.id + "'"
                                          : "more than one package has id '" + request.id + "'"));
            return kFailed;
        }
        const auto found_record = Deployment::describe(found.packages.front().Get(), false);
        out_.line(Records::package(found_record));
        // winget install of what is installed: an upgrade when there is one, else "already
        // installed" (0x8A150061), as winget.exe does. The API would install it again.
        Verb verb = request.verb;
        if (verb == Verb::Install && found_record.installed && !request.force && request.version.empty()) {
            if (!found_record.update_available) {
                ResultRecord r{.op = Operation::Install, .id = request.id, .version = found_record.installed_version};
                r.already_installed = true;
                r.extended_error = static_cast<std::int32_t>(0x8A150061U);
                out_.line(Records::result(r));
                return kFailed;
            }
            verb = Verb::Upgrade;
        }
        ProgressThrottle throttle;
        const auto sink = [this, &throttle](const ProgressRecord& p) {
            if (throttle.admit(p, ProgressThrottle::Clock::now())) {
                out_.line(Records::progress(p));
            }
        };
        auto* package = found.packages.front().Get();
        const auto result = removing ? d.uninstall(package, request, sink, cancel_)
                                     : d.install(package, request,
                                                 verb == Verb::Upgrade ? Operation::Upgrade : Operation::Install,
                                                 sink, cancel_);
        out_.line(Records::result(result));
        if (result.cancelled) {
            return kCancelled;
        }
        return result.ok() ? kDone : kFailed;
    }

    Output& out_;
    CancelSource& cancel_;
};

}

}

namespace lsw::winget {

int WingetMode::run(const std::vector<std::wstring>& args) {
    Output out;
    const auto parsed = RequestParser::parse(utf8_args(args));
    if (const auto* error = std::get_if<UsageError>(&parsed)) {
        out.line(Records::error("usage", 0, error->message));
        return kUsage;
    }
    const auto& request = std::get<Request>(parsed);
    if (request.help) {
        out.text(std::string{RequestParser::usage()});
        return kDone;
    }
    if (!metadata_present()) {
        out.line(Records::error("activate", 0,
                                "Microsoft.Management.Deployment.winmd is not next to the exe"));
        return kUnavailable;
    }
    if (FAILED(::CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
        out.line(Records::error("activate", 0, "CoInitializeEx failed"));
        return kUnavailable;
    }
    trace_enabled = request.trace;
    CancelSource cancel;
    g_cancel = &cancel;
    ::SetConsoleCtrlHandler(on_console_signal, TRUE);
    if (request.cancel_on_stdin) {
        watch_stdin(cancel);
    }

    int code = kFailed;
    try {
        code = Runner{out, cancel}.run(request);
    } catch (const ComError& e) {
        out.line(Records::error(e.stage(), e.code(), e.what()));
        code = e.stage() == "activate" ? kUnavailable : kFailed;
    } catch (const std::exception& e) {
        out.line(Records::error("internal", 0, e.what()));
    }
    // No CoUninitialize: a server call stuck in RPC must not keep the process alive.
    ::ExitProcess(static_cast<UINT>(code));
}

}
