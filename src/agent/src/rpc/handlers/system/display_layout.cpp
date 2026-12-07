#include "lsw/agent/win/display_layout.hpp"

#include "lsw/agent/rpc/auto_register.hpp"
#include "lsw/agent/rpc/handler.hpp"
#include "lsw/linkproto/commands.hpp"

#include <string>

namespace lsw::agent::rpc::handlers {

struct DisplayLayoutHandler : RpcHandler {
    nlohmann::json handle(const nlohmann::json&, RpcContext&) override {
        nlohmann::json reply = win::DisplayLayout::describe();
        reply["ok"] = true;
        return reply;
    }

    [[nodiscard]] log::Level request_level() const override { return log::Level::Trace; }

    [[nodiscard]] std::string summarize(const nlohmann::json& reply) const override {
        return std::to_string(reply.value("screens", nlohmann::json::array()).size()) +
               " screens, input desktop " + reply.value("input_desktop", std::string{});
    }

    [[nodiscard]] Placement placement() const override { return Placement::UserSession; }
};

}  // namespace lsw::agent::rpc::handlers

LSW_REGISTER_RPC(lsw::agent::rpc::handlers::DisplayLayoutHandler,
                 ::lsw::linkproto::cmd::kDisplayLayout)
