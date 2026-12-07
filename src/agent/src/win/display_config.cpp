#include "lsw/agent/win/display_config.hpp"

#include "lsw/agent/log.hpp"

#include <set>

namespace lsw::agent::win {

DisplayConfig DisplayConfig::active() {
    DisplayConfig config;
    for (;;) {
        UINT32 path_count = 0;
        UINT32 mode_count = 0;
        if (const LONG sized =
                ::GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &path_count, &mode_count);
            sized != ERROR_SUCCESS) {
            LSW_AGENT_WARN("display config: GetDisplayConfigBufferSizes failed: {}", sized);
            return config;
        }
        config.paths_.resize(path_count);
        config.modes_.resize(mode_count);
        const LONG read =
            ::QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &path_count, config.paths_.data(),
                                 &mode_count, config.modes_.data(), nullptr);
        if (read == ERROR_INSUFFICIENT_BUFFER) {
            continue;
        }
        if (read != ERROR_SUCCESS) {
            LSW_AGENT_WARN("display config: QueryDisplayConfig failed: {}", read);
            config.paths_.clear();
            config.modes_.clear();
            return config;
        }
        config.paths_.resize(path_count);
        config.modes_.resize(mode_count);
        return config;
    }
}

std::wstring DisplayConfig::gdi_name(std::size_t path) const {
    DISPLAYCONFIG_SOURCE_DEVICE_NAME name{};
    name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
    name.header.size = sizeof(name);
    name.header.adapterId = paths_[path].sourceInfo.adapterId;
    name.header.id = paths_[path].sourceInfo.id;
    if (::DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS) {
        return {};
    }
    return name.viewGdiDeviceName;
}

std::wstring DisplayConfig::adapter_path(std::size_t path) const {
    DISPLAYCONFIG_ADAPTER_NAME name{};
    name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_ADAPTER_NAME;
    name.header.size = sizeof(name);
    name.header.adapterId = paths_[path].sourceInfo.adapterId;
    if (::DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS) {
        return {};
    }
    return name.adapterDevicePath;
}

bool DisplayConfig::basic_display(std::size_t path) const {
    return system::BasicDisplayPlan::basic_adapter(adapter_path(path));
}

std::optional<PixelRect> DisplayConfig::source_rect(std::size_t path) const {
    const UINT32 index = paths_[path].sourceInfo.modeInfoIdx;
    if (index >= modes_.size() || modes_[index].infoType != DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE) {
        return std::nullopt;
    }
    const DISPLAYCONFIG_SOURCE_MODE& mode = modes_[index].sourceMode;
    return PixelRect{mode.position.x, mode.position.y, static_cast<int>(mode.width),
                     static_cast<int>(mode.height)};
}

long DisplayConfig::apply(const system::BasicDisplayPlan::Plan& plan) const {
    std::vector<DISPLAYCONFIG_PATH_INFO> paths;
    std::vector<DISPLAYCONFIG_MODE_INFO> modes = modes_;
    std::set<UINT32> moved;
    for (const std::size_t index : plan.keep) {
        paths.push_back(paths_[index]);
        const UINT32 mode = paths_[index].sourceInfo.modeInfoIdx;
        if (mode < modes.size() && modes[mode].infoType == DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE &&
            moved.insert(mode).second) {
            modes[mode].sourceMode.position.x += plan.shift_x;
            modes[mode].sourceMode.position.y += plan.shift_y;
        }
    }
    return ::SetDisplayConfig(static_cast<UINT32>(paths.size()), paths.data(),
                              static_cast<UINT32>(modes.size()), modes.data(),
                              SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_SAVE_TO_DATABASE |
                                  SDC_ALLOW_CHANGES);
}

}  // namespace lsw::agent::win
