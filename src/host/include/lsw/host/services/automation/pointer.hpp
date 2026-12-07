#pragma once

#include "lsw/host/services/automation/automation.hpp"
#include "lsw/host/services/automation/outcome.hpp"
#include "lsw/host/services/automation/qmp_input.hpp"
#include "lsw/host/services/automation/tablet_mapping.hpp"

#include <QPoint>
#include <QString>
#include <QStringList>
#include <chrono>
#include <nlohmann/json_fwd.hpp>
#include <optional>

namespace lsw::host::services::automation {

// The mouse action: moves, clicks, drags and scrolls through the VM's USB tablet, from desktop,
// window, client, boot screen or raw tablet coordinates. After moving to desktop, window or
// client coordinates it reads where Windows put the pointer, so a tablet that maps differently
// than TabletMapping assumes shows up in the answer.
class Pointer {
public:
    // The guest polls the tablet: a move it has not read yet before a press would land the press
    // where the pointer was.
    static constexpr std::chrono::milliseconds kSettle{30};
    static constexpr std::chrono::milliseconds kBetweenClicks{60};
    static constexpr std::chrono::milliseconds kDragStep{15};
    static constexpr std::chrono::milliseconds kBetweenNotches{30};
    static constexpr int kOffBy = 2;

    explicit Pointer(Automation& automation) : automation_(automation), input_(automation.qmp()) {}

    // args: the mouse action's, validated.
    [[nodiscard]] Outcome act(const nlohmann::json& args);

private:
    // The coordinates' space: a mapping onto the tablet (none for tablet coordinates) and the
    // offset of a window or its client area.
    struct Space {
        std::optional<TabletMapping> mapping;
        QPoint origin;
        bool readable = false;
    };

    [[nodiscard]] Outcome space_of(const QString& coordinates, const nlohmann::json& window,
                                   Space* space);
    [[nodiscard]] Outcome to_tablet(const Space& space, QPoint point, QPoint* tablet) const;
    [[nodiscard]] Outcome perform(const QString& command, const nlohmann::json& args,
                                  std::optional<QPoint> at, std::optional<QPoint> to);
    [[nodiscard]] Outcome button(const QString& name, std::chrono::milliseconds hold);

    Automation& automation_;
    QmpInput input_;
};

}  // namespace lsw::host::services::automation
