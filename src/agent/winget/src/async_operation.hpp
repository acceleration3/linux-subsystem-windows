#pragma once

#include "winrt_support.hpp"

#include <atomic>
#include <cstdio>
#include <functional>
#include <memory>
#include <mutex>

namespace lsw::winget {
// IAsyncInfo is not in the generated header: it is a Windows.Foundation interface with a fixed IID.
struct IAsyncInfoAbi : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE get_Id(UINT32* id) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Status(abi::wf::AsyncStatus* status) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_ErrorCode(HRESULT* code) = 0;
    virtual HRESULT STDMETHODCALLTYPE Cancel() = 0;
    virtual HRESULT STDMETHODCALLTYPE Close() = 0;
};

}

namespace lsw::winget::abi {
template<>
struct Iid<IAsyncInfoAbi> {
    static constexpr GUID value = GUID{0x00000036, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
};
}

namespace lsw::winget {
// --trace: delegate queries and calls and how a wait ended, on stderr.
inline bool trace_enabled = false;

// A WinRT delegate the COM server calls back: Handler is one of the generated handler instances,
// whose Invoke takes the operation and one more argument. It must not answer IAgileObject: the
// server would then call the delegate's proxy from one of its worker threads, and every progress
// and completion call fails there with RPC_E_WRONG_THREAD (0x8001010E, in winget's
// WinGetCOM-*.log). Not agile, COM marshals it normally, and in this MTA process the calls still
// arrive on any of its threads.
template<class Handler, class Operation, class Arg>
class Delegate final : public Handler {
public:
    using Fn = std::function<void(Operation*, Arg)>;

    [[nodiscard]] static ComPtr<Handler> make(Fn fn) {
        ComPtr<Handler> out;
        out.Attach(new Delegate{std::move(fn)});
        return out;
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (out == nullptr) {
            return E_POINTER;
        }
        static constexpr GUID kUnknown{0x00000000, 0x0000, 0x0000, {0xc0, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x46}};
        const bool ours = iid == abi::iid_of<Handler> || iid == kUnknown;
        if (trace_enabled) {
            std::fprintf(stderr, "trace: delegate %08lx QueryInterface %08lx-%04x-%04x %s\n",
                         static_cast<unsigned long>(abi::iid_of<Handler>.Data1), static_cast<unsigned long>(iid.Data1),
                         iid.Data2, iid.Data3, ours ? "accepted" : "refused");
        }
        if (ours) {
            *out = static_cast<Handler*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override { return ++refs_; }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG left = --refs_;
        if (left == 0) {
            delete this;
        }
        return left;
    }

    HRESULT STDMETHODCALLTYPE Invoke(Operation* operation, Arg arg) override {
        if (trace_enabled) {
            std::fprintf(stderr, "trace: delegate %08lx Invoke\n", static_cast<unsigned long>(abi::iid_of<Handler>.Data1));
        }
        try {
            fn_(operation, arg);
        } catch (...) {
            return E_FAIL;
        }
        return S_OK;
    }

private:
    explicit Delegate(Fn fn) : fn_{std::move(fn)} {}
    ~Delegate() = default;

    Fn fn_;
    std::atomic<ULONG> refs_{1};
};

// The one operation a run may cancel, and whether a cancel was asked for before it started.
class CancelSource {
public:
    void request();
    [[nodiscard]] bool requested() const noexcept { return requested_.load(); }

    void attach(ComPtr<IAsyncInfoAbi> operation);
    void detach();

private:
    std::mutex mutex_;
    ComPtr<IAsyncInfoAbi> current_;
    std::atomic<bool> requested_{false};
};

struct AsyncOutcome {
    abi::wf::AsyncStatus status = abi::wf::AsyncStatus::Started;
    HRESULT error = S_OK;
};

// Waits for an IAsyncOperationWithProgress, passing each progress report on as it comes.
template<class R, class P>
[[nodiscard]] AsyncOutcome wait_for(abi::wf::IAsyncOperationWithProgress<R, P>* operation,
                                    std::function<void(const P&)> on_progress, CancelSource& cancel) {
    using Op = abi::wf::IAsyncOperationWithProgress<R, P>;
    struct State {
        HANDLE done = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
        std::atomic<abi::wf::AsyncStatus> status{abi::wf::AsyncStatus::Started};
        std::mutex mutex;
        std::function<void(const P&)> on_progress;
        ~State() { ::CloseHandle(done); }
    };
    auto state = std::make_shared<State>();
    state->on_progress = std::move(on_progress);

    auto progress = Delegate<abi::wf::AsyncOperationProgressHandler<R, P>, Op, P>::make(
        [state](Op*, P p) {
            const std::lock_guard lock{state->mutex};
            if (state->on_progress) {
                state->on_progress(p);
            }
        });
    auto completed = Delegate<abi::wf::AsyncOperationWithProgressCompletedHandler<R, P>, Op, abi::wf::AsyncStatus>::make(
        [state](Op*, abi::wf::AsyncStatus s) {
            state->status = s;
            ::SetEvent(state->done);
        });
    check(operation->put_Progress(progress.Get()), "wait", "IAsyncOperationWithProgress::put_Progress");
    check(operation->put_Completed(completed.Get()), "wait", "IAsyncOperationWithProgress::put_Completed");

    auto info = try_query<IAsyncInfoAbi>(operation);
    cancel.attach(info);
    AsyncOutcome outcome;
    // The completion callback is the signal; the poll only notices a server that died without one.
    while (::WaitForSingleObject(state->done, 2000) == WAIT_TIMEOUT) {
        if (!info) {
            continue;
        }
        auto polled = abi::wf::AsyncStatus::Started;
        if (const HRESULT hr = info->get_Status(&polled); FAILED(hr)) {
            state->status = abi::wf::AsyncStatus::Error;
            outcome.error = hr;
            break;
        }
        if (polled != abi::wf::AsyncStatus::Started) {
            if (trace_enabled) {
                std::fprintf(stderr, "trace: the poll, not the callback, saw the end (status %d)\n",
                             static_cast<int>(polled));
            }
            state->status = polled;
            break;
        }
    }
    cancel.detach();
    {
        // A report still on its way must not reach a caller that has returned.
        const std::lock_guard lock{state->mutex};
        state->on_progress = nullptr;
    }

    outcome.status = state->status.load();
    if (outcome.status == abi::wf::AsyncStatus::Error && info && outcome.error == S_OK) {
        info->get_ErrorCode(&outcome.error);
    }
    return outcome;
}

}
