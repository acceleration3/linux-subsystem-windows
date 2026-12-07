#include "lsw/agent/win/display_scale.hpp"

#include "lsw/agent/log.hpp"
#include "lsw/agent/system/scale_steps.hpp"
#include "lsw/agent/win/display_config.hpp"

// clang-format off
#include <windows.h>
// clang-format on

#include <cstdint>

namespace lsw::agent::win {

namespace {
constexpr auto kGetDpiScale = static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(0xFFFFFFFDu);
constexpr auto kSetDpiScale = static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(0xFFFFFFFCu);

struct GetDpiScale {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    std::int32_t min_relative;
    std::int32_t current_relative;
    std::int32_t max_relative;
};

struct SetDpiScale {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    std::int32_t relative;
};

}

DisplayScale::Outcome DisplayScale::apply(int percent) {
    Outcome outcome;
    const DisplayConfig config = DisplayConfig::active();
    for (const DISPLAYCONFIG_PATH_INFO& path : config.paths()) {
        GetDpiScale current{};
        current.header.type = kGetDpiScale;
        current.header.size = sizeof(current);
        current.header.adapterId = path.sourceInfo.adapterId;
        current.header.id = path.sourceInfo.id;
        if (const LONG got = ::DisplayConfigGetDeviceInfo(&current.header); got != ERROR_SUCCESS) {
            LSW_AGENT_WARN("display scale: source {} has no scale to read: {}", path.sourceInfo.id,
                           got);
            continue;
        }
        const system::ScaleSteps steps{-current.min_relative, current.max_relative};
        const int relative = steps.relative_for(percent);
        if (relative != current.current_relative) {
            SetDpiScale wanted{};
            wanted.header.type = kSetDpiScale;
            wanted.header.size = sizeof(wanted);
            wanted.header.adapterId = path.sourceInfo.adapterId;
            wanted.header.id = path.sourceInfo.id;
            wanted.relative = relative;
            if (const LONG set = ::DisplayConfigSetDeviceInfo(&wanted.header); set != ERROR_SUCCESS) {
                LSW_AGENT_WARN("display scale: source {} refused {} %: {}", path.sourceInfo.id,
                               steps.percent_at(relative), set);
                continue;
            }
        }
        ++outcome.displays;
        outcome.percent = steps.percent_at(relative);
        LSW_AGENT_INFO("display scale: source {} at {} % (asked {} %)", path.sourceInfo.id,
                       outcome.percent, percent);
    }
    return outcome;
}

}
