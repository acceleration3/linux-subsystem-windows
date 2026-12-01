#include "lsw/agent/core/services.hpp"
#include "lsw/agent/pkg/package_service.hpp"
#include "lsw/agent/rpc/auto_register.hpp"
#include "lsw/agent/rpc/handler.hpp"
#include "lsw/linkproto/commands.hpp"

#include <string>

namespace lsw::agent::rpc::handlers {
struct PkgStatusHandler : RpcHandler {
    nlohmann::json handle(const nlohmann::json& params, RpcContext& ctx) override {
        return ctx.services.packages().status(params);
    }

    [[nodiscard]] Placement placement() const override { return Placement::Worker; }

    [[nodiscard]] std::string summarize(const nlohmann::json& reply) const override {
        return std::string{"available="} + (reply.value("available", false) ? "true" : "false");
    }
};

}

LSW_REGISTER_RPC(lsw::agent::rpc::handlers::PkgStatusHandler, ::lsw::linkproto::cmd::kPkgStatus)
