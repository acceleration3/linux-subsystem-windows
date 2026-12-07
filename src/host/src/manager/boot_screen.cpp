#include "lsw/host/manager/boot_screen.hpp"

#include "lsw/base/log.hpp"
#include "lsw/host/ui/vnc_view.hpp"

#include <QVBoxLayout>
#include <QWidget>

#include <sys/stat.h>
#include <utility>

namespace lsw::host::manager {

namespace {
constexpr int kWidth = 1024;
constexpr int kHeight = 768;

bool is_socket(const QString& path) {
    struct stat st {};
    return !path.isEmpty() && ::stat(path.toLocal8Bit().constData(), &st) == 0 && S_ISSOCK(st.st_mode);
}
}

BootScreen::BootScreen(QString title, Hooks hooks, QObject* parent)
    : QObject(parent), title_(std::move(title)), hooks_(std::move(hooks)) {
    socket_poll_.setInterval(kSocketPollMs);
    connect(&socket_poll_, &QTimer::timeout, this, [this] {
        socket_waited_ms_ += kSocketPollMs;
        if (!running_ || online_) {
            socket_poll_.stop();
        } else if (available()) {
            socket_poll_.stop();
            Q_EMIT availability_changed();
            if (hooks_.automatic()) {
                open_window(true);
            }
        } else if (socket_waited_ms_ >= kSocketWaitMs) {
            socket_poll_.stop();
            LSW_DEBUG("boot screen: the VM has no boot screen socket; nothing to show");
        }
    });
    restart_grace_.setSingleShot(true);
    restart_grace_.setInterval(kRestartGraceMs);
    connect(&restart_grace_, &QTimer::timeout, this, [this] {
        if (running_ && !online_) {
            LSW_INFO("boot screen: the guest agent went away while the VM runs; Windows is restarting");
            look_for_socket();
        }
    });
    desktop_wait_.setSingleShot(true);
    desktop_wait_.setInterval(kDesktopWaitMs);
    connect(&desktop_wait_, &QTimer::timeout, this, [this] {
        if (awaiting_desktop_) {
            LSW_WARN("boot screen: the desktop window was not ready after {} s; closing the boot screen",
                     kDesktopWaitMs / 1000);
            close();
        }
    });
}

BootScreen::~BootScreen() {
    if (window_ != nullptr) {
        delete window_.data();
    }
}

bool BootScreen::available() const { return running_ && is_socket(hooks_.socket()); }

QString BootScreen::socket() const {
    if (!running_) {
        return {};
    }
    const QString path = hooks_.socket();
    return is_socket(path) ? path : QString();
}

void BootScreen::look_for_socket() {
    socket_waited_ms_ = 0;
    socket_poll_.start();
}

void BootScreen::begin(bool running, bool online) {
    running_ = running;
    online_ = online;
    if (running_ && !online_) {
        look_for_socket();
    }
}

void BootScreen::vm_running(bool running) {
    if (running == running_) {
        return;
    }
    running_ = running;
    if (!running_) {
        online_ = false;
        socket_poll_.stop();
        restart_grace_.stop();
        close();
        Q_EMIT availability_changed();
        return;
    }
    if (!online_) {
        look_for_socket();
    }
}

void BootScreen::agent_online(bool online) {
    if (online == online_) {
        return;
    }
    online_ = online;
    if (!online_) {
        if (running_) {
            restart_grace_.start();
        }
        return;
    }
    restart_grace_.stop();
    socket_poll_.stop();
    Q_EMIT availability_changed();
    if (showing()) {
        hand_over();
    }
}

void BootScreen::hand_over() {
    if (hooks_.desktop_open()) {
        LSW_INFO("boot screen: Windows is up and the desktop window is open; closing the boot screen");
        close();
        return;
    }
    LSW_INFO("boot screen: Windows is up; opening the desktop window in its place");
    awaiting_desktop_ = true;
    desktop_wait_.start();
    hooks_.open_desktop();
}

void BootScreen::desktop_ready() {
    if (awaiting_desktop_) {
        close();
    }
}

void BootScreen::desktop_failed(const QString& reason) {
    if (awaiting_desktop_) {
        LSW_WARN("boot screen: the desktop window failed ({}); closing the boot screen", reason.toStdString());
        close();
    }
}

void BootScreen::show() {
    if (window_ != nullptr) {
        window_->raise();
        window_->activateWindow();
        return;
    }
    if (available()) {
        open_window(false);
    }
}

void BootScreen::close() {
    awaiting_desktop_ = false;
    desktop_wait_.stop();
    if (window_ != nullptr) {
        window_->close();
    }
}

void BootScreen::open_window(bool hand_over_when_up) {
    if (window_ != nullptr) {
        return;
    }
    auto* window = new QWidget;
    window->setAttribute(Qt::WA_DeleteOnClose);
    window->setWindowTitle(title_);
    window->resize(kWidth, kHeight);
    auto* layout = new QVBoxLayout(window);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* view = new ui::VncView(window);
    view->setMinimumHeight(0);
    view->set_interactive(true);
    layout->addWidget(view);
    connect(window, &QObject::destroyed, this, [this] {
        LSW_INFO("boot screen: the window closed");
        awaiting_desktop_ = false;
        desktop_wait_.stop();
        Q_EMIT closed();
    });
    window_ = window;
    view->connect_to_socket(hooks_.socket());
    window->show();
    view->setFocus(Qt::OtherFocusReason);
    LSW_INFO("boot screen: showing the guest's boot screen");
    Q_EMIT shown();
    if (hand_over_when_up && online_) {
        hand_over();
    }
}

}
