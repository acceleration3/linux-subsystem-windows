#include "lsw/host/manager/boot_screen.hpp"
#include "lsw/host/ui/vnc_keysym.hpp"

#include <QApplication>
#include <QDeadlineTimer>
#include <QTemporaryDir>

#include <cstdio>
#include <cstring>
#include <functional>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

using lsw::host::manager::BootScreen;

namespace {

int g_failures = 0;

void check(bool ok, const char* label) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", label);
    if (!ok) {
        ++g_failures;
    }
}

bool wait_until(const std::function<bool()>& done, int ms) {
    QDeadlineTimer deadline(ms);
    while (!done() && !deadline.hasExpired()) {
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    }
    return done();
}

void settle(int ms) {
    QDeadlineTimer deadline(ms);
    while (!deadline.hasExpired()) {
        QApplication::processEvents(QEventLoop::AllEvents, 20);
    }
}

// A unix socket that exists but takes no connection: the view's connect is refused at once instead of waiting
// for a VNC handshake.
int bound_socket(const QString& path) {
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    std::strncpy(addr.sun_path, path.toLocal8Bit().constData(), sizeof addr.sun_path - 1);
    if (::bind(fd, reinterpret_cast<const sockaddr*>(&addr), sizeof addr) != 0) {
        ::close(fd);
        return -1;
    }
    return fd;
}

struct Guest {
    QString socket;
    bool desktop = false;
    int desktops_opened = 0;

    BootScreen::Hooks hooks() {
        BootScreen::Hooks h;
        h.socket = [this] { return socket; };
        h.desktop_open = [this] { return desktop; };
        h.open_desktop = [this] { ++desktops_opened; };
        return h;
    }
};

}  // namespace

int main(int argc, char** argv) {
    QTemporaryDir home;
    qputenv("HOME", home.path().toUtf8());
    QApplication app(argc, argv);

    const QString path = home.filePath(QStringLiteral("lsw-boot.sock"));
    const int fd = bound_socket(path);
    check(fd >= 0, "the test socket is bound");

    {
        Guest guest;
        guest.socket = path;
        BootScreen boot(QStringLiteral("lsw boot screen"), guest.hooks());
        int changes = 0;
        QObject::connect(&boot, &BootScreen::availability_changed, [&] { ++changes; });
        boot.begin(false, false);
        check(!boot.showing() && !boot.available(), "a VM that is off has no boot screen");

        boot.vm_running(true);
        check(wait_until([&] { return changes == 1; }, 2000) && boot.available() && boot.socket() == path,
              "starting the VM finds it and says so once, for the preview and Open boot screen");
        settle(BootScreen::kSocketPollMs * 3);
        check(!boot.showing() && changes == 1, "but opens no window by itself");

        boot.show();
        check(boot.showing() && guest.desktops_opened == 0, "Open boot screen opens it");
        boot.agent_online(true);
        check(guest.desktops_opened == 1 && boot.awaiting_desktop() && boot.showing() && changes == 2,
              "once Windows is up the desktop window opens in its place, and the preview goes back to the desktop");
        boot.desktop_ready();
        check(wait_until([&] { return !boot.showing(); }, 1000), "and the boot screen gives way once it is ready");

        guest.desktop = false;
        boot.agent_online(false);
        settle(BootScreen::kRestartGraceMs / 2);
        check(changes == 2, "a short loss of the agent is not a restart");
        check(wait_until([&] { return changes == 3; }, BootScreen::kRestartGraceMs + 2000) && !boot.showing(),
              "Windows restarting while the VM runs brings the boot screen back to the preview, with no window");

        boot.show();
        guest.desktop = true;
        boot.agent_online(true);
        check(wait_until([&] { return !boot.showing(); }, 1000) && guest.desktops_opened == 1,
              "a desktop window that is still open takes over at once, and no second one is opened");

        guest.desktop = false;
        boot.agent_online(false);
        check(wait_until([&] { return boot.available() && changes == 5; }, BootScreen::kRestartGraceMs + 2000),
              "it is back on the next restart");
        boot.show();
        boot.agent_online(true);
        boot.desktop_failed(QStringLiteral("remotewin exited"));
        check(wait_until([&] { return !boot.showing(); }, 1000) && !boot.awaiting_desktop(),
              "a desktop window that fails closes it too");

        boot.agent_online(false);
        check(wait_until([&] { return changes == 7; }, BootScreen::kRestartGraceMs + 2000), "and again");
        boot.show();
        boot.vm_running(false);
        check(wait_until([&] { return !boot.showing(); }, 1000) && changes == 8 && boot.socket().isEmpty(),
              "the VM stopping closes it and takes it from the preview");
    }

    {
        Guest guest;
        guest.socket = path;
        BootScreen boot(QStringLiteral("lsw boot screen"), guest.hooks());
        boot.begin(true, true);
        settle(BootScreen::kSocketPollMs * 3);
        check(!boot.showing(), "a manager started beside a running Windows opens nothing");
        boot.show();
        check(!boot.showing() && guest.desktops_opened == 0,
              "and with Windows up there is no boot screen to open: Open desktop opens the desktop");
    }

    {
        Guest guest;
        guest.socket = path;
        BootScreen boot(QStringLiteral("lsw boot screen"), guest.hooks());
        boot.begin(true, false);
        check(wait_until([&] { return boot.available(); }, 2000) && !boot.showing(),
              "a manager started while Windows boots finds the boot screen and opens no window");
    }

    {
        Guest guest;
        BootScreen boot(QStringLiteral("lsw boot screen"), guest.hooks());
        boot.begin(false, false);
        boot.vm_running(true);
        settle(BootScreen::kSocketPollMs * 3);
        check(!boot.showing() && !boot.available(), "a VM without a boot screen has none to show");
    }

    using lsw::host::ui::VncKeysym;
    check(VncKeysym::of(Qt::Key_F2, 0xffbf, QString()) == 0xffbf, "a native keysym is sent as it is");
    check(VncKeysym::of(Qt::Key_F2, 0, QString()) == 0xffbf && VncKeysym::of(Qt::Key_F12, 0, QString()) == 0xffc9,
          "F keys map to XK_F1 onwards (F2 and Del open firmware setup, F12 the boot menu)");
    check(VncKeysym::of(Qt::Key_Escape, 0, QString()) == 0xff1b && VncKeysym::of(Qt::Key_Delete, 0, QString()) == 0xffff &&
              VncKeysym::of(Qt::Key_Down, 0, QString()) == 0xff54 && VncKeysym::of(Qt::Key_Return, 0, QString()) == 0xff0d,
          "Escape, Delete, the arrows and Return map to their keysyms");
    check(VncKeysym::of(Qt::Key_A, 0, QStringLiteral("a")) == 'a' && VncKeysym::of(Qt::Key_A, 0, QStringLiteral("A")) == 'A',
          "a printable key sends its text");
    check(VncKeysym::of(Qt::Key_E, 0, QString::fromUtf8("é")) == 0xe9 &&
              VncKeysym::of(Qt::Key_unknown, 0, QString::fromUtf8("€")) == 0x010020ac,
          "Latin-1 text is its own keysym and other text a Unicode keysym");
    check(VncKeysym::of(Qt::Key_unknown, 0, QString()) == 0, "a key with nothing to send sends nothing");

    ::close(fd);
    std::printf("%s (%d failures)\n", g_failures == 0 ? "PASS" : "FAIL", g_failures);
    return g_failures == 0 ? 0 : 1;
}
