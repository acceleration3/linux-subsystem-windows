#include "lsw/agent/win/display_layout.hpp"

#include "lsw/agent/util/text_encoding.hpp"
#include "lsw/agent/win/display_config.hpp"
#include "lsw/agent/win/input_desktop.hpp"

// clang-format off
#include <windows.h>
#include <shellscalingapi.h>
// clang-format on

#include <cmath>
#include <map>
#include <string>

namespace lsw::agent::win {

namespace {
constexpr double kBaseDpi = 96.0;

struct Monitors {
    std::map<std::wstring, std::wstring> adapters;
    std::map<std::wstring, bool> basic;
    nlohmann::json screens = nlohmann::json::array();
};

std::map<std::wstring, std::wstring> adapter_names() {
    std::map<std::wstring, std::wstring> names;
    DISPLAY_DEVICEW device{};
    device.cb = sizeof(device);
    for (DWORD index = 0; ::EnumDisplayDevicesW(nullptr, index, &device, 0) != FALSE; ++index) {
        names[device.DeviceName] = device.DeviceString;
        device = DISPLAY_DEVICEW{};
        device.cb = sizeof(device);
    }
    return names;
}

std::map<std::wstring, bool> basic_sources() {
    std::map<std::wstring, bool> basic;
    const DisplayConfig config = DisplayConfig::active();
    for (std::size_t path = 0; path < config.paths().size(); ++path) {
        basic[config.gdi_name(path)] = config.basic_display(path);
    }
    return basic;
}

BOOL CALLBACK add_monitor(HMONITOR monitor, HDC, LPRECT, LPARAM param) {
    auto* monitors = reinterpret_cast<Monitors*>(param);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (::GetMonitorInfoW(monitor, &info) == FALSE) {
        return TRUE;
    }
    UINT dpi_x = 0;
    UINT dpi_y = 0;
    if (FAILED(::GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dpi_x, &dpi_y))) {
        dpi_x = static_cast<UINT>(kBaseDpi);
    }
    const std::wstring name = info.szDevice;
    const auto adapter = monitors->adapters.find(name);
    const auto basic = monitors->basic.find(name);
    nlohmann::json screen = {
        {"name", util::TextEncoding::to_utf8(name)},
        {"primary", (info.dwFlags & MONITORINFOF_PRIMARY) != 0},
        {"dpi", dpi_x},
        {"scale_percent", static_cast<int>(std::lround(dpi_x * 100.0 / kBaseDpi))},
        {"adapter", adapter != monitors->adapters.end()
                        ? util::TextEncoding::to_utf8(adapter->second)
                        : std::string{}},
        {"basic_display", basic != monitors->basic.end() && basic->second},
    };
    screen.update(PixelRect{info.rcMonitor.left, info.rcMonitor.top,
                            info.rcMonitor.right - info.rcMonitor.left,
                            info.rcMonitor.bottom - info.rcMonitor.top}
                      .json());
    monitors->screens.push_back(std::move(screen));
    return TRUE;
}

}  // namespace

PixelRect DisplayLayout::virtual_screen() {
    return {::GetSystemMetrics(SM_XVIRTUALSCREEN), ::GetSystemMetrics(SM_YVIRTUALSCREEN),
            ::GetSystemMetrics(SM_CXVIRTUALSCREEN), ::GetSystemMetrics(SM_CYVIRTUALSCREEN)};
}

nlohmann::json DisplayLayout::describe() {
    Monitors monitors;
    monitors.adapters = adapter_names();
    monitors.basic = basic_sources();
    ::EnumDisplayMonitors(nullptr, nullptr, &add_monitor, reinterpret_cast<LPARAM>(&monitors));
    POINT cursor{};
    ::GetCursorPos(&cursor);
    return {
        {"virtual", virtual_screen().json()},
        {"screens", std::move(monitors.screens)},
        {"cursor", {{"x", cursor.x}, {"y", cursor.y}}},
        {"input_desktop", InputDesktop::name()},
    };
}

}  // namespace lsw::agent::win
