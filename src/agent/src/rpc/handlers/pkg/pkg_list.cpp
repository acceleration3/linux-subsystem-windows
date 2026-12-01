#include "lsw/agent/core/services.hpp"
#include "lsw/agent/pkg/package_service.hpp"
#include "lsw/agent/rpc/auto_register.hpp"
#include "lsw/agent/rpc/handler.hpp"
#include "lsw/linkproto/commands.hpp"

#include <string>

namespace lsw::agent::rpc::handlers {
struct PkgListHandler : RpcHandler {
    nlohmann::json handle(const nlohmann::json& params, RpcContext& ctx) override {
        return ctx.services.packages().list(params);
    }

    [[nodiscard]] Placement placement() const override { return Placement::Worker; }

    [[nodiscard]] std::string summarize(const nlohmann::json& reply) const override {
        return std::to_string(reply.value("packages", nlohmann::json::array()).size()) + " packages";
    }
};

}

LSW_REGISTER_RPC(lsw::agent::rpc::handlers::PkgListHandler, ::lsw::linkproto::cmd::kPkgList)
