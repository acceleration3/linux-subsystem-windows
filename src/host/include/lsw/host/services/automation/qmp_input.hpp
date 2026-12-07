#pragma once

#include "lsw/host/services/automation/qmp_channel.hpp"

#include <QJsonArray>
#include <QPoint>
#include <QString>
#include <QStringList>

namespace lsw::host::services::automation {

// Keys and pointer events through QEMU's virtual PS/2 keyboard and USB tablet
// (input-send-event), so they reach whatever the guest shows: firmware, the boot manager, the
// login screen and UAC's secure desktop included.
//
// Each call is one input-send-event, and QEMU hands the tablet one report per command: a button
// pressed and released in the same command would never be seen, so they are separate calls.
// The PS/2 keyboard drops what does not fit its 16-byte queue, so a command carries one chord
// or one typed character, and callers pause between them.
class QmpInput {
public:
    explicit QmpInput(QmpChannel& qmp) : qmp_(qmp) {}

    // Presses the keys in order.
    [[nodiscard]] QmpChannel::Answer press(const QStringList& qcodes);

    // Releases the keys in reverse order.
    [[nodiscard]] QmpChannel::Answer release(const QStringList& qcodes);

    // Presses and releases the keys: one typed character.
    [[nodiscard]] QmpChannel::Answer tap(const QStringList& qcodes);

    [[nodiscard]] QmpChannel::Answer move(QPoint tablet);

    // left, middle, right, side or extra.
    [[nodiscard]] QmpChannel::Answer button_down(const QString& button);
    [[nodiscard]] QmpChannel::Answer button_up(const QString& button);

    // One notch of wheel-up or wheel-down.
    [[nodiscard]] QmpChannel::Answer wheel(const QString& button);

    [[nodiscard]] static QJsonObject command(const QJsonArray& events);

private:
    [[nodiscard]] QmpChannel::Answer send(const QJsonArray& events);

    QmpChannel& qmp_;
};

}  // namespace lsw::host::services::automation
