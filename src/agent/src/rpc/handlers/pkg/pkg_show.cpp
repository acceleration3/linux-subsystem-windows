#include "lsw/agent/core/services.hpp"
#include "lsw/agent/pkg/package_service.hpp"
#include "lsw/agent/rpc/auto_register.hpp"
#include "lsw/agent/rpc/handler.hpp"
#include "lsw/linkproto/commands.hpp"

#include <string>

namespace lsw::agent::rpc::handlers {
struct PkgShowHandler : RpcHandler {
    nlohmann::json handle(const nlohmann::json& params, RpcContext& ctx) override {
        return ctx.services.packages().show(params);
    }

    [[nodiscard]] Placement placement() const override { return Placement::Worker; }
};

}

LSW_REGISTER_RPC(lsw::agent::rpc::handlers::PkgShowHandler, ::lsw::linkproto::cmd::kPkgShow)
