#include "lsw/host/mcp/tools/list_windows_tool.hpp"

#include "lsw/host/link/agent_reply.hpp"
#include "lsw/host/link/agent_rpc_client.hpp"
#include "lsw/host/mcp/json_schema.hpp"
#include "lsw/host/mcp/tool_result.hpp"

#include "lsw/linkproto/commands.hpp"

namespace lsw::host::mcp {

std::string ListWindowsTool::name() const { return "list_windows"; }

std::string ListWindowsTool::description() const {
    return "Enumerate top-level visible windows in the VM, topmost first. Returns {hwnd, pid, "
           "root_pid, title, exe_path, minimized, maximized} per window, and its visible frame "
           "in desktop pixels: x, y, width, height, client_x and client_y (the client area's "
           "origin) and foreground from an agent that lists window_rects in system_info's "
           "features; screen_x, screen_y, client_w and client_h (the same frame) from older "
           "ones. find_windows filters them by title, regex, exe or pid; window_action, "
           "wait_window, screenshot and mouse take an hwnd.";
}

nlohmann::json ListWindowsTool::input_schema() const { return JsonSchema::no_args(); }

nlohmann::json ListWindowsTool::call(const nlohmann::json&) {
    return ToolResult::from_reply(agent_.request(linkproto::cmd::kListWindows));
}

}
