#include "lsw/host/vm/boot_display.hpp"

namespace lsw::host::vm {

QStringList BootDisplay::qemu_args(const QString& socket) {
    QString path = socket;
    path.replace(QLatin1Char(','), QStringLiteral(",,"));
    return {QStringLiteral("-device"), QStringLiteral("ramfb,id=%1").arg(kDeviceId), QStringLiteral("-vnc"),
            QStringLiteral("unix:%1,display=%2").arg(path, kDeviceId)};
}

}
