#pragma once

// What a guest agent says it can do, in system_info's "features" list. A manager checks the list before it relies on
// one: an agent from an older release answers system_info without the list, and the manager then falls back or says
// the guest needs its update.
namespace lsw::linkproto::feature {
inline constexpr const char* kScreenshot    = "screenshot";
inline constexpr const char* kDisplayLayout = "display_layout";
inline constexpr const char* kTypeText      = "type_text";
inline constexpr const char* kWindowFocus   = "window_focus";
inline constexpr const char* kWindowMove    = "window_move";
inline constexpr const char* kWindowRects   = "window_rects";
// The agent keeps the Microsoft Basic Display Driver's monitor off while another monitor is on, so the boot screen
// the manager adds (a ramfb framebuffer, which Windows drives with that driver) does not become a second desktop.
inline constexpr const char* kBootDisplay   = "boot_display";
}
