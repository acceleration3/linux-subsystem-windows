#include "lsw/host/services/guest_commands.hpp"

#include "lsw/base/log.hpp"
#include "lsw/host/config/manager_settings.hpp"
#include "lsw/host/platform/tool_process.hpp"

#include <QProcess>

namespace lsw::host::services {

namespace {

using K = config::ManagerSettings::Key;

constexpr int kBeforeStartTimeoutMs = 120'000;
const QString kShell = QStringLiteral("/bin/sh");

QString last_line(const QByteArray& text) {
    const QList<QByteArray> lines = text.trimmed().split('\n');
    return lines.isEmpty() ? QString{} : QString::fromLocal8Bit(lines.last()).trimmed();
}

}  // namespace

GuestCommands::GuestCommands(const config::ManagerSettings& settings, QObject* parent)
    : QObject(parent), settings_(settings) {}

bool GuestCommands::before_start(QString* why) const {
    const QString command = settings_.string_value(K::kBeforeStartCommand).trimmed();
    if (command.isEmpty()) {
        return true;
    }
    LSW_INFO("start: running the command set to run before Windows starts: {}",
             command.toStdString());
    QString error;
    if (platform::run_tool(kShell, {QStringLiteral("-c"), command}, kBeforeStartTimeoutMs, nullptr,
                           &error)) {
        return true;
    }
    LSW_ERROR("start: the command to run before Windows starts failed: {}", error.toStdString());
    if (why != nullptr) {
        *why = QStringLiteral("The command set to run before Windows starts failed: %1. It is in "
                              "Settings, under Startup.")
                   .arg(error);
    }
    return false;
}

void GuestCommands::after_stop() {
    const QString command = settings_.string_value(K::kAfterStopCommand).trimmed();
    if (command.isEmpty()) {
        return;
    }
    LSW_INFO("stop: running the command set to run after Windows stops: {}", command.toStdString());
    auto* process = new QProcess(this);
    connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) {
            return;
        }
        LSW_ERROR("stop: the command to run after Windows stops would not start: {}",
                  process->errorString().toStdString());
        process->deleteLater();
        Q_EMIT after_stop_finished(false);
    });
    connect(process, &QProcess::finished, this,
            [this, process](int exit_code, QProcess::ExitStatus status) {
                const bool ok = status == QProcess::NormalExit && exit_code == 0;
                if (ok) {
                    LSW_INFO("stop: the command to run after Windows stops ended");
                } else {
                    LSW_ERROR("stop: the command to run after Windows stops failed (exit {}): {}",
                              exit_code,
                              last_line(process->readAllStandardError()).toStdString());
                }
                process->deleteLater();
                Q_EMIT after_stop_finished(ok);
            });
    process->start(kShell, {QStringLiteral("-c"), command});
}

}  // namespace lsw::host::services
