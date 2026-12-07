#pragma once

#include "lsw/host/mcp/mcp_tool.hpp"

#include <functional>
#include <memory>
#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace lsw::host::services::automation {
class Actions;
struct Outcome;
}  // namespace lsw::host::services::automation

namespace lsw::host::mcp {

// One MCP tool over the guest automation actions: its name, description and schema come from
// ActionSpecs, and it runs the action `lsw-manager auto` and macros run. None needs the agent
// to be targeted: key presses, the mouse and the boot screen go through QEMU.
class AutomationTool final : public IMcpTool {
public:
    using Handler = std::function<nlohmann::json(const nlohmann::json& args)>;

    AutomationTool(std::string name, std::string description, nlohmann::json schema,
                   Handler handler);

    [[nodiscard]] std::string name() const override { return name_; }

    [[nodiscard]] std::string description() const override { return description_; }

    [[nodiscard]] nlohmann::json input_schema() const override { return schema_; }

    [[nodiscard]] bool requires_agent() const override { return false; }

    [[nodiscard]] nlohmann::json call(const nlohmann::json& args) override;

    // screenshot, display_layout, find_windows, window_action, wait_window, key_press,
    // type_text, mouse and run_macro.
    [[nodiscard]] static std::vector<std::unique_ptr<AutomationTool>>
    all(services::automation::Actions& actions);

    // The detail as JSON text, with the image when there is one; or the error and its failure
    // word, as an error.
    [[nodiscard]] static nlohmann::json result_of(const services::automation::Outcome& outcome);

private:
    std::string name_;
    std::string description_;
    nlohmann::json schema_;
    Handler handler_;
};

}  // namespace lsw::host::mcp
