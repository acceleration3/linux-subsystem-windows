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
    bool automatic = true;
    bool desktop = false;
    int desktops_opened = 0;

    BootScreen::Hooks hooks() {
        BootScreen::Hooks h;
        h.socket = [this] { return socket; };
        h.automatic = [this] { return automatic; };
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
        boot.begin(false, false);
        check(!boot.showing() && !boot.available(), "a VM that is off has no boot screen");

        boot.vm_running(true);
        check(wait_until([&] { return boot.showing(); }, 2000), "the boot screen opens when the VM starts");

        boot.agent_online(true);
        check(guest.desktops_opened == 1 && boot.awaiting_desktop() && boot.showing(),
              "once Windows is up the desktop window opens and the boot screen waits for it");
        boot.desktop_ready();
        check(wait_until([&] { return !boot.showing(); }, 1000),
              "and gives way to the desktop window once that is ready");

        guest.desktop = false;
        boot.agent_online(false);
        settle(BootScreen::kRestartGraceMs / 2);
        check(!boot.showing(), "a short loss of the agent does not open it");
        check(wait_until([&] { return boot.showing(); }, BootScreen::kRestartGraceMs + 2000),
              "Windows restarting while the VM runs opens it again");

        guest.desktop = true;
        boot.agent_online(true);
        check(wait_until([&] { return !boot.showing(); }, 1000) && guest.desktops_opened == 1,
              "a desktop window that is still open takes over at once, and no second one is opened");

        guest.desktop = false;
        boot.agent_online(false);
        check(wait_until([&] { return boot.showing(); }, BootScreen::kRestartGraceMs + 2000), "it reopens");
        boot.agent_online(true);
        boot.desktop_failed(QStringLiteral("remotewin exited"));
        check(wait_until([&] { return !boot.showing(); }, 1000) && !boot.awaiting_desktop(),
              "a desktop window that fails closes it too");

        boot.agent_online(false);
        check(wait_until([&] { return boot.showing(); }, BootScreen::kRestartGraceMs + 2000), "and again");
        boot.vm_running(false);
        check(wait_until([&] { return !boot.showing(); }, 1000), "the VM stopping closes it");
    }

    {
        Guest guest;
        guest.socket = path;
        guest.automatic = false;
        BootScreen boot(QStringLiteral("lsw boot screen"), guest.hooks());
        int changes = 0;
        QObject::connect(&boot, &BootScreen::availability_changed, [&] { ++changes; });
        boot.begin(false, false);
        boot.vm_running(true);
        settle(BootScreen::kSocketPollMs * 3);
        check(!boot.showing(), "with the setting off it does not open by itself");
        check(boot.available() && boot.socket() == path && changes == 1,
              "but it is found and said once, so the preview shows it and Open desktop becomes Open boot screen");
        boot.show();
        check(boot.showing() && guest.desktops_opened == 0, "Open boot screen opens it");
        boot.agent_online(true);
        check(changes == 2, "Windows coming up says it again, so the preview and the button go back to the desktop");
        boot.vm_running(false);
        check(changes == 3 && boot.socket().isEmpty(), "and so does the VM stopping");
    }

    {
        Guest guest;
        guest.socket = path;
        BootScreen boot(QStringLiteral("lsw boot screen"), guest.hooks());
        boot.begin(true, true);
        settle(BootScreen::kSocketPollMs * 3);
        check(!boot.showing(), "a manager started beside a running Windows opens nothing");
        boot.show();
        check(boot.showing() && guest.desktops_opened == 0 && !boot.awaiting_desktop(),
              "opened by hand while Windows is up, it stays and opens no desktop window");
    }

    {
        Guest guest;
        guest.socket = path;
        BootScreen boot(QStringLiteral("lsw boot screen"), guest.hooks());
        boot.begin(true, false);
        check(wait_until([&] { return boot.showing(); }, 2000), "a manager started while Windows boots shows it");
    }

    {
        Guest guest;
        BootScreen boot(QStringLiteral("lsw boot screen"), guest.hooks());
        boot.begin(false, false);
        boot.vm_running(true);
        settle(BootScreen::kSocketPollMs * 3);
        check(!boot.showing() && !boot.available(), "a VM without a boot screen opens nothing");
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
