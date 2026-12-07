#include "lsw/agent/rpc/auto_register.hpp"
#include "lsw/agent/rpc/handler.hpp"
#include "lsw/agent/rpc/params.hpp"
#include "lsw/agent/session/helper_protocol.hpp"
#include "lsw/agent/win/key_strokes.hpp"
#include "lsw/agent/win/keyboard.hpp"
#include "lsw/linkproto/commands.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <stdexcept>
#include <string>

namespace lsw::agent::rpc::handlers {

namespace {
constexpr int kMostDelayMs = 1000;
// The service stops waiting for the session helper's answer after kHelperCallTimeout.
constexpr auto kMostTyping = session::kHelperCallTimeout - std::chrono::seconds(2);

}  // namespace

struct TypeTextHandler : RpcHandler {
    nlohmann::json handle(const nlohmann::json& params, RpcContext&) override {
        const Params p{params, linkproto::cmd::kTypeText};
        const auto characters = win::KeyStrokes::of(p.require_string("text"));
        const std::chrono::milliseconds delay{
            std::clamp(p.get("char_delay_ms", 0), 0, kMostDelayMs)};
        if (delay * static_cast<long long>(characters.size()) > kMostTyping) {
            return {{"ok", false},
                    {"error", std::to_string(characters.size()) + " characters " +
                                  std::to_string(delay.count()) + " ms apart take longer than " +
                                  std::to_string(kMostTyping.count()) +
                                  " ms; send the text in parts"}};
        }
        try {
            return {{"ok", true},
                    {"sent", static_cast<std::uint64_t>(win::Keyboard::type(characters, delay))}};
        } catch (const std::runtime_error& e) {
            return {{"ok", false}, {"error", e.what()}};
        }
    }

    [[nodiscard]] bool log_request_body() const override { return false; }

    [[nodiscard]] std::string summarize(const nlohmann::json& reply) const override {
        return reply.value("ok", false) ? std::to_string(reply.value("sent", 0)) + " typed"
                                        : "refused: " + reply.value("error", std::string{});
    }

    [[nodiscard]] Placement placement() const override { return Placement::UserSession; }
};

}  // namespace lsw::agent::rpc::handlers

LSW_REGISTER_RPC(lsw::agent::rpc::handlers::TypeTextHandler, ::lsw::linkproto::cmd::kTypeText)
