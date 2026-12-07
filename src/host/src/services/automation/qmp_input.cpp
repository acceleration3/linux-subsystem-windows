#include "lsw/host/services/automation/qmp_input.hpp"

namespace lsw::host::services::automation {

namespace {

QJsonObject key_event(const QString& qcode, bool down) {
    return {{QStringLiteral("type"), QStringLiteral("key")},
            {QStringLiteral("data"),
             QJsonObject{{QStringLiteral("down"), down},
                         {QStringLiteral("key"),
                          QJsonObject{{QStringLiteral("type"), QStringLiteral("qcode")},
                                      {QStringLiteral("data"), qcode}}}}}};
}

QJsonObject button_event(const QString& button, bool down) {
    return {{QStringLiteral("type"), QStringLiteral("btn")},
            {QStringLiteral("data"),
             QJsonObject{{QStringLiteral("down"), down}, {QStringLiteral("button"), button}}}};
}

QJsonObject axis_event(const char* axis, int value) {
    return {{QStringLiteral("type"), QStringLiteral("abs")},
            {QStringLiteral("data"), QJsonObject{{QStringLiteral("axis"), QLatin1String(axis)},
                                                 {QStringLiteral("value"), value}}}};
}

}  // namespace

QJsonObject QmpInput::command(const QJsonArray& events) {
    return {{QStringLiteral("execute"), QStringLiteral("input-send-event")},
            {QStringLiteral("arguments"), QJsonObject{{QStringLiteral("events"), events}}}};
}

QmpChannel::Answer QmpInput::send(const QJsonArray& events) {
    return qmp_.execute(command(events));
}

QmpChannel::Answer QmpInput::press(const QStringList& qcodes) {
    QJsonArray events;
    for (const auto& qcode : qcodes) {
        events.append(key_event(qcode, true));
    }
    return send(events);
}

QmpChannel::Answer QmpInput::release(const QStringList& qcodes) {
    QJsonArray events;
    for (auto it = qcodes.crbegin(); it != qcodes.crend(); ++it) {
        events.append(key_event(*it, false));
    }
    return send(events);
}

QmpChannel::Answer QmpInput::tap(const QStringList& qcodes) {
    QJsonArray events;
    for (const auto& qcode : qcodes) {
        events.append(key_event(qcode, true));
    }
    for (auto it = qcodes.crbegin(); it != qcodes.crend(); ++it) {
        events.append(key_event(*it, false));
    }
    return send(events);
}

QmpChannel::Answer QmpInput::move(QPoint tablet) {
    return send({axis_event("x", tablet.x()), axis_event("y", tablet.y())});
}

QmpChannel::Answer QmpInput::button_down(const QString& button) {
    return send({button_event(button, true)});
}

QmpChannel::Answer QmpInput::button_up(const QString& button) {
    return send({button_event(button, false)});
}

QmpChannel::Answer QmpInput::wheel(const QString& button) {
    return send({button_event(button, true), button_event(button, false)});
}

}  // namespace lsw::host::services::automation
