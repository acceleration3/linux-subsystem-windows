#include "lsw/agent/rpc/auto_register.hpp"
#include "lsw/agent/rpc/handler.hpp"
#include "lsw/agent/rpc/params.hpp"
#include "lsw/agent/win/window.hpp"
#include "lsw/agent/win/window_move.hpp"
#include "lsw/linkproto/commands.hpp"

#include <cstdint>
#include <stdexcept>
#include <string>

namespace lsw::agent::rpc::handlers {
struct WindowCommandHandler : RpcHandler {
    nlohmann::json handle(const nlohmann::json& params, RpcContext& ) override {
        const Params p{params, linkproto::cmd::kWindowCommand};
        const auto hwnd = p.require_hwnd();
        const auto command = p.get("command", std::string{});
        try {
            if (command == "focus") {
                const auto front = static_cast<std::uint64_t>(win::Window::focus(hwnd));
                return {{"ok", true}, {"foreground", front}};
            }
            if (command == "move") {
                nlohmann::json r = win::Window::move(hwnd, win::WindowMove{params}).json();
                r["ok"] = true;
                return r;
            }
        } catch (const std::runtime_error& e) {
            return {{"ok", false}, {"error", e.what()}};
        }
        const bool ok = win::Window::system_command(hwnd, command);
        nlohmann::json r = {{"ok", ok}};
        if (!ok) {
            r["error"] = "unknown or unsupported command: " + command;
        }
        return r;
    }

    [[nodiscard]] std::string summarize(const nlohmann::json& reply) const override {
        return std::string{"ok="} + (reply.value("ok", false) ? "true" : "false");
    }

    [[nodiscard]] Placement placement() const override { return Placement::UserSession; }
};

}

LSW_REGISTER_RPC(lsw::agent::rpc::handlers::WindowCommandHandler,
                 ::lsw::linkproto::cmd::kWindowCommand)
