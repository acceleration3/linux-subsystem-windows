#pragma once

#include "lsw/host/mcp/mcp_tool.hpp"

#include <chrono>
#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace lsw::host::services {
class PackagesService;
}

namespace lsw::host::mcp {

// One MCP tool over PackagesService. Its handler runs on the service's thread, makes the same
// service call the Packages page and `lsw pkg` make, and answers with the service's JSON.
class PackageTool final : public IMcpTool {
public:
    using Answer = std::function<void(nlohmann::json result)>;
    using Handler = std::function<void(services::PackagesService& service,
                                       const nlohmann::json& args, Answer answer)>;

    PackageTool(std::string name, std::string description, nlohmann::json schema,
                services::PackagesService& service, Handler handler);

    [[nodiscard]] std::string name() const override { return name_; }

    [[nodiscard]] std::string description() const override { return description_; }

    [[nodiscard]] nlohmann::json input_schema() const override { return schema_; }

    [[nodiscard]] bool requires_agent() const override { return false; }

    [[nodiscard]] nlohmann::json call(const nlohmann::json& args) override;

    void set_wait_limit(std::chrono::milliseconds limit) { limit_ = limit; }

    [[nodiscard]] static std::vector<std::unique_ptr<PackageTool>>
    all(services::PackagesService& service);

private:
    std::string name_;
    std::string description_;
    nlohmann::json schema_;
    services::PackagesService& service_;
    Handler handler_;
    std::chrono::milliseconds limit_{std::chrono::minutes(3)};
};

}  // namespace lsw::host::mcp
