#pragma once

#include "lsw/host/services/automation/action_args.hpp"
#include "lsw/host/services/automation/automation.hpp"
#include "lsw/host/services/automation/keyboard.hpp"
#include "lsw/host/services/automation/outcome.hpp"
#include "lsw/host/services/automation/pointer.hpp"

#include <QString>
#include <chrono>
#include <cstdint>
#include <nlohmann/json_fwd.hpp>
#include <optional>

namespace lsw::host::services::automation {

// Runs the actions ActionSpecs describes, with their arguments as JSON: the one code path behind
// the MCP tools, `lsw-manager auto` and every macro step.
class Actions {
public:
    static constexpr std::chrono::milliseconds kWaitWindow{10000};
    static constexpr std::chrono::milliseconds kPoll{200};

    explicit Actions(Automation& automation)
        : automation_(automation), keyboard_(automation), pointer_(automation) {}

    [[nodiscard]] Automation& automation() noexcept { return automation_; }

    // Validates args first (Invalid names what is wrong). timeout: a macro step's, which bounds
    // its RPCs and waits; nullopt keeps each action's own.
    [[nodiscard]] Outcome run(const QString& action, const nlohmann::json& args,
                              std::optional<std::chrono::milliseconds> timeout = std::nullopt);

private:
    using Timeout = std::optional<std::chrono::milliseconds>;

    [[nodiscard]] Outcome screenshot(const ActionArgs& args, Timeout timeout);
    [[nodiscard]] Outcome boot_screenshot(const ActionArgs& args);
    [[nodiscard]] Outcome display_layout(Timeout timeout);
    [[nodiscard]] Outcome find_windows(const nlohmann::json& args);
    [[nodiscard]] Outcome window_action(const ActionArgs& args, Timeout timeout);
    [[nodiscard]] Outcome wait_window(const nlohmann::json& args, Timeout timeout);
    [[nodiscard]] Outcome assert_window(const nlohmann::json& args);
    [[nodiscard]] Outcome key_press(const ActionArgs& args);
    [[nodiscard]] Outcome type_text(const ActionArgs& args, Timeout timeout);
    [[nodiscard]] Outcome launch(const ActionArgs& args, Timeout timeout);
    [[nodiscard]] Outcome uia(const QString& action, const ActionArgs& args, Timeout timeout);

    // An hwnd as it is, or the window a query object names.
    [[nodiscard]] Outcome hwnd_of(const nlohmann::json& window, std::uint64_t* hwnd);

    Automation& automation_;
    Keyboard keyboard_;
    Pointer pointer_;
};

}  // namespace lsw::host::services::automation
