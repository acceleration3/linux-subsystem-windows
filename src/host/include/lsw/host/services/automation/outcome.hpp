#pragma once

#include "lsw/host/services/automation/screenshot.hpp"

#include <QString>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>

namespace lsw::host::services::automation {

// What one automation call did: its detail on success, or why it did not. The failure picks the
// CLI's exit code and the word MCP clients get.
struct Outcome {
    enum class Failure : std::uint8_t {
        None,
        Invalid,
        Offline,
        Unreachable,
        TooOld,
        NoBootScreen,
        NotFound,
        Timeout,
        Refused,
    };

    Failure failure = Failure::None;
    QString error;
    nlohmann::json detail = nlohmann::json::object();
    std::optional<Screenshot> image;

    [[nodiscard]] bool ok() const noexcept { return failure == Failure::None; }

    [[nodiscard]] static Outcome done(nlohmann::json detail = nlohmann::json::object());
    [[nodiscard]] static Outcome fail(Failure failure, QString error);

    [[nodiscard]] static const char* word(Failure failure);
};

}  // namespace lsw::host::services::automation
