#include "lsw/host/services/automation/outcome.hpp"

#include <utility>

namespace lsw::host::services::automation {

Outcome Outcome::done(nlohmann::json detail) {
    Outcome outcome;
    outcome.detail = detail.is_object() ? std::move(detail) : nlohmann::json::object();
    return outcome;
}

Outcome Outcome::fail(Failure failure, QString error) {
    Outcome outcome;
    outcome.failure = failure;
    outcome.error = std::move(error);
    return outcome;
}

const char* Outcome::word(Failure failure) {
    switch (failure) {
    case Failure::None:
        return "none";
    case Failure::Invalid:
        return "invalid";
    case Failure::Offline:
        return "offline";
    case Failure::Unreachable:
        return "agent_unreachable";
    case Failure::TooOld:
        return "agent_too_old";
    case Failure::NoBootScreen:
        return "no_boot_screen";
    case Failure::NotFound:
        return "not_found";
    case Failure::Timeout:
        return "timeout";
    case Failure::Refused:
        break;
    }
    return "refused";
}

}  // namespace lsw::host::services::automation
