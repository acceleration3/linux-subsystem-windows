#include "lsw/host/services/automation/pointer.hpp"

#include "lsw/host/services/automation/action_args.hpp"
#include "lsw/host/services/automation/boot_capture.hpp"
#include "lsw/host/services/automation/key_names.hpp"
#include "lsw/linkproto/features.hpp"

#include <QImage>
#include <cstdlib>
#include <nlohmann/json.hpp>

namespace lsw::host::services::automation {

namespace {

using Failure = Outcome::Failure;
using nlohmann::json;
using namespace std::chrono_literals;

json point_json(QPoint point) {
    return {{"x", point.x()}, {"y", point.y()}};
}

}  // namespace

Outcome Pointer::space_of(const QString& coordinates, const json& window, Space* space) {
    if (coordinates == QLatin1String("tablet")) {
        return Outcome::done();
    }
    if (coordinates == QLatin1String("boot")) {
        QImage screen;
        if (Outcome shot = BootCapture(automation_.qmp()).capture(&screen); !shot.ok()) {
            return shot;
        }
        space->mapping = TabletMapping(QRect(QPoint(0, 0), screen.size()));
        return Outcome::done();
    }
    DisplayLayout layout;
    if (Outcome got = automation_.layout(&layout); !got.ok()) {
        return got;
    }
    space->mapping = TabletMapping::over_desktop(layout);
    space->readable = true;
    if (coordinates == QLatin1String("desktop")) {
        return Outcome::done();
    }
    GuestWindow target;
    if (Outcome found = automation_.resolve(window, &target); !found.ok()) {
        return found;
    }
    if (target.minimized) {
        return Outcome::fail(
            Failure::Invalid,
            QStringLiteral("%1 is minimized: restore or focus it first").arg(target.label()));
    }
    if (coordinates == QLatin1String("window")) {
        space->origin = target.bounds.topLeft();
        return Outcome::done();
    }
    if (!target.client_origin) {
        if (Outcome needed = automation_.need(linkproto::feature::kWindowRects,
                                              QStringLiteral("client coordinates"));
            !needed.ok()) {
            return needed;
        }
        return Outcome::fail(
            Failure::Refused,
            QStringLiteral("the agent gave no client area for %1").arg(target.label()));
    }
    space->origin = *target.client_origin;
    return Outcome::done();
}

Outcome Pointer::to_tablet(const Space& space, QPoint point, QPoint* tablet) const {
    if (!space.mapping) {
        const QRect axes(0, 0, TabletMapping::kRange, TabletMapping::kRange);
        if (!axes.contains(point)) {
            return Outcome::fail(Failure::Invalid,
                                 QStringLiteral("tablet coordinates go from 0 to %1, not %2,%3")
                                     .arg(TabletMapping::kRange - 1)
                                     .arg(point.x())
                                     .arg(point.y()));
        }
        *tablet = point;
        return Outcome::done();
    }
    const QPoint pixel = space.origin + point;
    const QRect span = space.mapping->span();
    if (!span.contains(pixel)) {
        return Outcome::fail(Failure::Invalid,
                             QStringLiteral("%1,%2 is outside what the pointer reaches: %3,%4 "
                                            "to %5,%6")
                                 .arg(pixel.x())
                                 .arg(pixel.y())
                                 .arg(span.left())
                                 .arg(span.top())
                                 .arg(span.right())
                                 .arg(span.bottom()));
    }
    *tablet = space.mapping->to_tablet(pixel);
    return Outcome::done();
}

Outcome Pointer::button(const QString& name, std::chrono::milliseconds hold) {
    if (const auto down = input_.button_down(name); !down.ok()) {
        return Automation::from_qmp(down);
    }
    Automation::pause(hold);
    auto up = input_.button_up(name);
    if (!up.ok()) {
        up = input_.button_up(name);
    }
    return Automation::from_qmp(up);
}

Outcome Pointer::perform(const QString& command, const json& json_args, std::optional<QPoint> at,
                         std::optional<QPoint> to) {
    const ActionArgs args(json_args);
    const QString name = args.text("button", QStringLiteral("left"));
    if (at) {
        if (const auto moved = input_.move(*at); !moved.ok()) {
            return Automation::from_qmp(moved);
        }
        if (command == QLatin1String("move")) {
            return Outcome::done();
        }
        Automation::pause(kSettle);
    }
    if (command == QLatin1String("click")) {
        const auto count = args.integer("count", 1);
        for (std::int64_t i = 0; i < count; ++i) {
            if (i > 0) {
                Automation::pause(kBetweenClicks);
            }
            if (Outcome clicked = button(name, args.ms("hold_ms", 40ms)); !clicked.ok()) {
                return clicked;
            }
        }
        return Outcome::done();
    }
    if (command == QLatin1String("down")) {
        return Automation::from_qmp(input_.button_down(name));
    }
    if (command == QLatin1String("up")) {
        return Automation::from_qmp(input_.button_up(name));
    }
    if (command == QLatin1String("drag")) {
        if (const auto down = input_.button_down(name); !down.ok()) {
            return Automation::from_qmp(down);
        }
        const auto hold = args.ms("hold_ms", 100ms);
        Automation::pause(hold);
        const auto steps = static_cast<int>(args.integer("steps", 10));
        QmpChannel::Answer moved;
        moved.state = QmpChannel::Answer::State::Done;
        for (int i = 1; i <= steps && moved.ok(); ++i) {
            const QPoint step = *at + (*to - *at) * i / steps;
            moved = input_.move(step);
            Automation::pause(kDragStep);
        }
        if (moved.ok()) {
            Automation::pause(hold);
        }
        auto up = input_.button_up(name);
        if (!up.ok()) {
            up = input_.button_up(name);
        }
        return Automation::from_qmp(moved.ok() ? up : moved);
    }
    const QString direction = args.text("direction", QStringLiteral("down"));
    const bool sideways = direction == QLatin1String("left") || direction == QLatin1String("right");
    const QString wheel = direction == QLatin1String("up") || direction == QLatin1String("left")
                              ? QStringLiteral("wheel-up")
                              : QStringLiteral("wheel-down");
    const QStringList shift{QStringLiteral("shift")};
    if (sideways) {
        if (const auto held = input_.press(shift); !held.ok()) {
            return Automation::from_qmp(held);
        }
    }
    QmpChannel::Answer turned;
    turned.state = QmpChannel::Answer::State::Done;
    const auto amount = args.integer("amount", 1);
    for (std::int64_t i = 0; i < amount && turned.ok(); ++i) {
        if (i > 0) {
            Automation::pause(kBetweenNotches);
        }
        turned = input_.wheel(wheel);
    }
    if (sideways) {
        const auto released = input_.release(shift);
        if (turned.ok()) {
            turned = released;
        }
    }
    return Automation::from_qmp(turned);
}

Outcome Pointer::act(const json& json_args) {
    const ActionArgs args(json_args);
    const QString command = args.text("command");
    const QString coordinates = args.text("coordinates", QStringLiteral("desktop"));
    Space space;
    std::optional<QPoint> at;
    std::optional<QPoint> to;
    std::optional<QPoint> end_pixel;
    if (args.has("x")) {
        if (Outcome got = space_of(coordinates, args.raw("window"), &space); !got.ok()) {
            return got;
        }
        const QPoint first(static_cast<int>(args.integer("x", 0)),
                           static_cast<int>(args.integer("y", 0)));
        QPoint tablet;
        if (Outcome mapped = to_tablet(space, first, &tablet); !mapped.ok()) {
            return mapped;
        }
        at = tablet;
        end_pixel = space.origin + first;
        if (args.has("to_x")) {
            const QPoint last(static_cast<int>(args.integer("to_x", 0)),
                              static_cast<int>(args.integer("to_y", 0)));
            if (Outcome mapped = to_tablet(space, last, &tablet); !mapped.ok()) {
                return mapped;
            }
            to = tablet;
            end_pixel = space.origin + last;
        }
    }
    QStringList modifiers;
    QString why;
    if (const auto chords = KeyNames::sequence(args.texts("modifiers"), &why)) {
        for (const auto& chord : *chords) {
            for (const auto& key : chord) {
                if (!modifiers.contains(key)) {
                    modifiers << key;
                }
            }
        }
    }
    Outcome result;
    {
        const auto lock = automation_.hold_input();
        if (!modifiers.isEmpty()) {
            if (const auto held = input_.press(modifiers); !held.ok()) {
                return Automation::from_qmp(held);
            }
        }
        result = perform(command, json_args, at, to);
        if (!modifiers.isEmpty()) {
            const auto released = input_.release(modifiers);
            if (result.ok() && !released.ok()) {
                result = Automation::from_qmp(released);
            }
        }
    }
    if (!result.ok()) {
        return result;
    }
    json detail = {{"command", command.toStdString()}, {"coordinates", coordinates.toStdString()}};
    const auto end_tablet = to ? to : at;
    if (end_tablet) {
        detail["tablet"] = point_json(*end_tablet);
    }
    if (end_pixel && space.mapping) {
        detail[space.readable ? "desktop" : "boot"] = point_json(*end_pixel);
    }
    if (end_pixel && space.readable) {
        // Read back after the guest has polled the tablet at least once.
        Automation::pause(60ms);
        DisplayLayout after;
        if (automation_.layout(&after).ok() && after.cursor) {
            detail["cursor"] = point_json(*after.cursor);
            if (std::abs(after.cursor->x() - end_pixel->x()) > kOffBy ||
                std::abs(after.cursor->y() - end_pixel->y()) > kOffBy) {
                detail["warning"] =
                    QStringLiteral("Windows put the pointer at %1,%2, not at %3,%4: the tablet "
                                   "does not map onto the virtual desktop as assumed")
                        .arg(after.cursor->x())
                        .arg(after.cursor->y())
                        .arg(end_pixel->x())
                        .arg(end_pixel->y())
                        .toStdString();
            }
        }
    }
    return Outcome::done(std::move(detail));
}

}  // namespace lsw::host::services::automation
