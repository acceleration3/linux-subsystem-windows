#include "lsw/host/config/manager_settings.hpp"
#include "lsw/host/config/settings.hpp"
#include "lsw/host/config/vm_record.hpp"
#include "lsw/host/services/guest_commands.hpp"
#include "lsw/host/services/guest_starter.hpp"
#include "lsw/host/vm/libvirt_connection.hpp"
#include "lsw/host/vm/lifecycle.hpp"

#include <QCoreApplication>
#include <QDeadlineTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QUuid>

#include <cstdio>

namespace {

using lsw::host::config::ManagerSettings;
using K = ManagerSettings::Key;

int failures = 0;

void check(bool ok, const char* what) {
    std::printf("  %s %s\n", ok ? "ok" : "FAIL", what);
    if (!ok) {
        ++failures;
    }
}

}  // namespace

int main(int argc, char** argv) {
    QTemporaryDir home;
    qputenv("XDG_CONFIG_HOME", home.path().toUtf8());
    qputenv("XDG_DATA_HOME", home.path().toUtf8());
    QCoreApplication app(argc, argv);
    std::printf("guest_commands: the user's commands around the guest's life\n");

    ManagerSettings settings;
    check(settings.string_value(K::kBeforeStartCommand).isEmpty() &&
              settings.string_value(K::kAfterStopCommand).isEmpty(),
          "no command is set until the user sets one");
    check(!ManagerSettings::needs_restart(K::kBeforeStartCommand) &&
              !ManagerSettings::needs_restart(K::kAfterStopCommand),
          "a command applies from the next start or stop, with no restart of Windows");

    lsw::host::services::GuestCommands commands(settings);
    QString why;
    check(commands.before_start(&why) && why.isEmpty(), "with no command a start goes on");

    const QString before = home.filePath(QStringLiteral("before ran"));
    settings.set_value(K::kBeforeStartCommand, QStringLiteral("echo one > '%1' && echo two >> '%1'").arg(before));
    check(commands.before_start(&why), "a command that succeeds lets the start go on");
    QFile ran(before);
    check(ran.open(QIODevice::ReadOnly) && ran.readAll() == "one\ntwo\n",
          "the whole line went to the shell");

    settings.set_value(K::kBeforeStartCommand,
                       QStringLiteral("echo 'modprobe: ERROR: could not insert kvm_amd' >&2; exit 3"));
    check(!commands.before_start(&why), "a command that fails stops the start");
    check(why.contains(QStringLiteral("could not insert kvm_amd")) &&
              why.contains(QStringLiteral("exit 3")),
          "and the reason carries what the command said and its exit code");

    {
        // The command runs before anything else of a start: a start it fails never reaches libvirt,
        // and the reason is where every caller of a start reads it.
        lsw::host::config::Settings paths;
        lsw::host::vm::LibvirtConnection libvirt;
        lsw::host::vm::Lifecycle lifecycle{libvirt};
        const lsw::host::services::GuestStarter starter(lifecycle, paths, settings);
        lsw::host::config::VmRecord record;
        record.uuid = QUuid::createUuid();
        record.first_boot_done = true;
        bool cold = false;
        check(starter.start(record, std::nullopt, &cold) != 0 && cold,
              "a start is given up when the command fails");
        check(lifecycle.last_error().contains(QStringLiteral("could not insert kvm_amd")),
              "the start's error is the command's");
    }

    const QString after = home.filePath(QStringLiteral("after"));
    bool finished = false;
    bool succeeded = false;
    QObject::connect(&commands, &lsw::host::services::GuestCommands::after_stop_finished,
                     [&](bool ok) {
                         finished = true;
                         succeeded = ok;
                     });
    const auto wait = [&finished] {
        QDeadlineTimer deadline(10'000);
        while (!finished && !deadline.hasExpired()) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        }
    };
    commands.after_stop();
    check(!finished, "with no command nothing runs after a stop");

    settings.set_value(K::kAfterStopCommand, QStringLiteral("touch '%1'").arg(after));
    commands.after_stop();
    check(!finished, "the command after a stop does not hold the manager up");
    wait();
    check(finished && succeeded && QFile::exists(after), "it runs, and its end is told");

    finished = false;
    settings.set_value(K::kAfterStopCommand, QStringLiteral("exit 1"));
    commands.after_stop();
    wait();
    check(finished && !succeeded, "its failure is told too");

    std::printf("RESULT %s %d failures\n", failures == 0 ? "PASS" : "FAIL", failures);
    return failures == 0 ? 0 : 1;
}
