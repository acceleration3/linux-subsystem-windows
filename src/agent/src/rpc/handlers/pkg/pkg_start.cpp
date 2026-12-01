#include "lsw/agent/core/services.hpp"
#include "lsw/agent/pkg/package_service.hpp"
#include "lsw/agent/rpc/auto_register.hpp"
#include "lsw/agent/rpc/handler.hpp"
#include "lsw/linkproto/commands.hpp"

#include <string>

namespace lsw::agent::rpc::handlers {
struct PkgStartHandler : RpcHandler {
    nlohmann::json handle(const nlohmann::json& params, RpcContext& ctx) override {
        return ctx.services.packages().start_job(params);
    }
};

}

LSW_REGISTER_RPC(lsw::agent::rpc::handlers::PkgStartHandler, ::lsw::linkproto::cmd::kPkgStart)
