#pragma once

#include <nlohmann/json.hpp>

namespace lsw::agent::system {
// system_info's "features": what this agent implements, so a manager can tell it from an agent of
// an older release.
class AgentFeatures {
public:
    AgentFeatures() = delete;

    [[nodiscard]] static nlohmann::json names();
};

}  // namespace lsw::agent::system
