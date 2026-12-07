#include "lsw/agent/win/display_config.hpp"

#include "lsw/agent/log.hpp"
#include "lsw/agent/system/basic_display_plan.hpp"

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

}  // namespace lsw::agent::win
