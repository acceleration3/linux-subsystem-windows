#include "lsw/agent/core/services.hpp"
#include "lsw/agent/pkg/package_service.hpp"
#include "lsw/agent/rpc/auto_register.hpp"
#include "lsw/agent/rpc/handler.hpp"
#include "lsw/linkproto/commands.hpp"

#include <string>

namespace lsw::agent::rpc::handlers {
struct PkgBootstrapHandler : RpcHandler {
    nlohmann::json handle(const nlohmann::json& , RpcContext& ctx) override {
        return ctx.services.packages().bootstrap();
    }

    [[nodiscard]] Placement placement() const override { return Placement::Worker; }
};

}

LSW_REGISTER_RPC(lsw::agent::rpc::handlers::PkgBootstrapHandler, ::lsw::linkproto::cmd::kPkgBootstrap)
