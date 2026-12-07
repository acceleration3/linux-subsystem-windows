#pragma once

#include "lsw/host/cli/area.hpp"

namespace lsw::host::cli {

// `lsw-manager auto`: guest automation, a front end over services::automation::Actions, the same
// actions the MCP tools and macros run. Commands that only need QEMU (key presses, the mouse
// with boot or tablet coordinates, the boot screen) never start or wait for Windows.
//
// clang-format off
// Parity: CLI command | MCP tool
//   auto screenshot [--out F] [--boot] [--window W|--title T...] [--rect X,Y,W,H] | screenshot
//   auto layout                                                                      | display_layout
//   auto windows [--title T] [--title-regex R] [--exe E] [--pid P]                   | find_windows
//   auto window <focus|move|minimize|maximize|restore|close> [--x --y --width --height] | window_action
//   auto wait-window [--until appears|disappears|title-changes] [--timeout MS]       | wait_window
//   auto key <keys>... [--hold MS] [--delay MS] [--repeat N]                         | key_press
//   auto type [<text>...|-] [--via auto|agent|keys] [--char-delay MS]                | type_text
//   auto click [<x> <y>] [--button B] [--count N] [--coordinates C]                  | mouse click
//   auto mouse <move|click|down|up|drag|scroll> [<x> <y> [<to-x> <to-y>]]             | mouse
//   auto run <file|-> [--output-dir D] [--continue] [--screenshot-on-error]          | run_macro
//   auto actions                                                                     | run_macro's description
// clang-format on
class AutoArea final : public Area {
public:
    [[nodiscard]] QString name() const override;
    [[nodiscard]] QString summary() const override;
    [[nodiscard]] QVector<CommandSpec> commands() const override;

    [[nodiscard]] ExitCode run(const Invocation& invocation, Context& context) override;
};

}  // namespace lsw::host::cli
