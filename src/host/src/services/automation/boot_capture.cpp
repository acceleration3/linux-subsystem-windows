#include "lsw/host/services/automation/boot_capture.hpp"

#include "lsw/host/vm/boot_display.hpp"

#include <QDir>
#include <QJsonArray>
#include <QTemporaryDir>
#include <optional>

namespace lsw::host::services::automation {

namespace {

using Failure = Outcome::Failure;

const QString& missing() {
    static const QString text =
        QStringLiteral(
            "the VM has no boot screen (QEMU device %1): the manager adds it to the VM once the "
            "guest agent keeps that monitor off (the boot_display feature), from the VM's next "
            "start")
            .arg(vm::BootDisplay::kDeviceId);
    return text;
}

// Whether QEMU has the device, by its id among the devices the VM's definition names; nullopt
// when QEMU does not say.
std::optional<bool> has_device(QmpChannel& qmp) {
    const auto answer = qmp.execute(
        {{QStringLiteral("execute"), QStringLiteral("qom-list")},
         {QStringLiteral("arguments"),
          QJsonObject{{QStringLiteral("path"), QStringLiteral("/machine/peripheral")}}}});
    if (!answer.ok() || !answer.value.isArray()) {
        return std::nullopt;
    }
    for (const auto& entry : answer.value.toArray()) {
        if (entry.toObject().value(QStringLiteral("name")).toString() ==
            vm::BootDisplay::kDeviceId) {
            return true;
        }
    }
    return false;
}

}  // namespace

Outcome BootCapture::capture(QImage* image) {
    if (has_device(qmp_) == false) {
        return Outcome::fail(Failure::NoBootScreen, missing());
    }
    // QEMU writes the file itself: the runtime folder is where it already makes its sockets.
    const QString runtime = qEnvironmentVariable("XDG_RUNTIME_DIR");
    QTemporaryDir dir((runtime.isEmpty() ? QDir::tempPath() : runtime) +
                      QStringLiteral("/lsw-boot-screen-XXXXXX"));
    if (!dir.isValid()) {
        return Outcome::fail(
            Failure::Refused,
            QStringLiteral("no temporary folder for the boot screen: %1").arg(dir.errorString()));
    }
    const QString file = dir.filePath(QStringLiteral("boot.ppm"));
    const auto answer =
        qmp_.execute({{QStringLiteral("execute"), QStringLiteral("screendump")},
                      {QStringLiteral("arguments"),
                       QJsonObject{{QStringLiteral("filename"), file},
                                   {QStringLiteral("device"), QString(vm::BootDisplay::kDeviceId)},
                                   {QStringLiteral("head"), 0}}}});
    if (answer.state == QmpChannel::Answer::State::Off) {
        return Outcome::fail(Failure::Offline, answer.error);
    }
    if (!answer.ok()) {
        if (answer.error.contains(vm::BootDisplay::kDeviceId)) {
            return Outcome::fail(Failure::NoBootScreen,
                                 QStringLiteral("%1 (QEMU: %2)").arg(missing(), answer.error));
        }
        if (answer.error.contains(QLatin1String("no surface"))) {
            return Outcome::fail(Failure::Refused,
                                 QStringLiteral("the boot screen shows nothing yet: the firmware "
                                                "has not drawn on it"));
        }
        return Outcome::fail(
            Failure::Refused,
            QStringLiteral("QEMU did not read the boot screen: %1").arg(answer.error));
    }
    QImage read(file);
    if (read.isNull()) {
        return Outcome::fail(Failure::Refused,
                             QStringLiteral("QEMU's picture of the boot screen does not read"));
    }
    *image = std::move(read);
    return Outcome::done({{"width", image->width()}, {"height", image->height()}});
}

}  // namespace lsw::host::services::automation
