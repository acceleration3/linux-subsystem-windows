#pragma once

#include <QObject>
#include <QString>

namespace lsw::host::config {
class ManagerSettings;
}

namespace lsw::host::services {

// The user's own host commands around the guest's life: one before Windows starts, one after it has
// stopped. Each is a line for /bin/sh, taken from the settings. A host may have to load a kernel
// module or stop a service that is in the way before a virtual machine can run, and undo it after.
class GuestCommands : public QObject {
    Q_OBJECT
public:
    explicit GuestCommands(const config::ManagerSettings& settings, QObject* parent = nullptr);

    // Runs the command and waits for it. False when it fails or does not end in time, with the
    // reason: Windows is then not started.
    [[nodiscard]] bool before_start(QString* why) const;

    // Starts the command and returns at once; its outcome goes to the log.
    void after_stop();

Q_SIGNALS:
    void after_stop_finished(bool ok);

private:
    const config::ManagerSettings& settings_;
};

}  // namespace lsw::host::services
