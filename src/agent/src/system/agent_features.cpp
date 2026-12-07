#include "lsw/agent/system/agent_features.hpp"

#include "lsw/linkproto/features.hpp"

namespace lsw::agent::system {

nlohmann::json AgentFeatures::names() {
    namespace feature = linkproto::feature;
    return nlohmann::json::array({feature::kWindowFocus, feature::kWindowMove,
                                  feature::kWindowRects, feature::kTypeText, feature::kScreenshot,
                                  feature::kDisplayLayout, feature::kBootDisplay});
}

}  // namespace lsw::agent::system
