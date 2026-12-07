#include "lsw/agent/system/agent_features.hpp"

#include "lsw/linkproto/features.hpp"

namespace lsw::agent::system {

nlohmann::json AgentFeatures::names() {
    return nlohmann::json::array({linkproto::feature::kWindowFocus, linkproto::feature::kWindowMove,
                                  linkproto::feature::kWindowRects});
}

}  // namespace lsw::agent::system
