#pragma once

#include <QJsonObject>
#include <QJsonValue>
#include <QString>
#include <cstdint>

namespace lsw::host::services::automation {

// QEMU's monitor of the VM (QMP), for what has to go around Windows: input through the virtual
// keyboard and tablet, and the boot screen.
class QmpChannel {
public:
    struct Answer {
        enum class State : std::uint8_t { Done, Off, Refused };

        State state = State::Refused;
        QJsonValue value;
        QString error;

        [[nodiscard]] bool ok() const noexcept { return state == State::Done; }
    };

    QmpChannel() = default;
    virtual ~QmpChannel() = default;
    QmpChannel(const QmpChannel&) = delete;
    QmpChannel& operator=(const QmpChannel&) = delete;

    // {"execute": ..., "arguments": ...}: QEMU's "return" when it ran, Off when there is no
    // running VM, Refused with QEMU's error otherwise.
    [[nodiscard]] virtual Answer execute(const QJsonObject& command) = 0;
};

}  // namespace lsw::host::services::automation
