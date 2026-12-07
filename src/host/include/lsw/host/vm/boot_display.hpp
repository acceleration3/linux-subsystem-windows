#pragma once

#include <QLatin1StringView>
#include <QString>
#include <QStringList>

namespace lsw::host::vm {
// The guest's boot screen: a ramfb framebuffer that the firmware, the Windows boot manager and Windows' early boot
// draw on, and a VNC server on a unix socket bound to it alone. The paravirtual GPU only shows Windows once its
// driver has started; this shows everything before, and recovery screens Windows draws without that driver.
class BootDisplay {
public:
    BootDisplay() = delete;

    static constexpr QLatin1StringView kDeviceId{"lsw-boot"};

    // QEMU's arguments for the boot screen with its VNC server on `socket`. The VNC server is bound to the ramfb
    // device by id: unbound, it shows QEMU's first console, which is the paravirtual GPU's.
    [[nodiscard]] static QStringList qemu_args(const QString& socket);
};

}
