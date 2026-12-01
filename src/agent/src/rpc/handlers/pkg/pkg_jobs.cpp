#include "lsw/agent/core/services.hpp"
#include "lsw/agent/pkg/package_service.hpp"
#include "lsw/agent/rpc/auto_register.hpp"
#include "lsw/agent/rpc/handler.hpp"
#include "lsw/linkproto/commands.hpp"

#include <string>

namespace lsw::agent::rpc::handlers {
struct PkgJobsHandler : RpcHandler {
    nlohmann::json handle(const nlohmann::json& params, RpcContext& ctx) override {
        return ctx.services.packages().jobs(params);
    }

    [[nodiscard]] log::Level request_level() const override { return log::Level::Trace; }

    [[nodiscard]] std::string summarize(const nlohmann::json& reply) const override {
        return std::to_string(reply.value("jobs", nlohmann::json::array()).size()) + " jobs";
    }
};

}

LSW_REGISTER_RPC(lsw::agent::rpc::handlers::PkgJobsHandler, ::lsw::linkproto::cmd::kPkgJobs)
