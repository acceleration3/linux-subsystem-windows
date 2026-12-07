#pragma once

#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

#include <functional>

namespace lsw::host::ui {
class VncView;
}

namespace lsw::host::manager {
// The guest's boot screen: the firmware, the Windows boot manager and Windows' early boot, which the paravirtual GPU
// cannot show before its driver starts. It follows whether the running VM has one (the Overview preview shows it while
// Windows starts) and opens it in a window only on request (Open boot screen); that window gives way to the desktop
// window once Windows is up.
class BootScreen : public QObject {
    Q_OBJECT
public:
    struct Hooks {
        // the boot screen's VNC socket, empty when the running VM has none
        std::function<QString()> socket;
        std::function<bool()> desktop_open;
        std::function<void()> open_desktop;
    };

    BootScreen(QString title, Hooks hooks, QObject* parent = nullptr);
    ~BootScreen() override;

    // the state when the manager starts
    void begin(bool running, bool online);
    void vm_running(bool running);
    void agent_online(bool online);
    void desktop_ready();
    void desktop_failed(const QString& reason);

    // opens the window (Open boot screen while Windows starts)
    void show();
    void close();

    [[nodiscard]] bool showing() const { return !window_.isNull(); }
    // the VM runs and has a boot screen
    [[nodiscard]] bool available() const;
    // its VNC socket, empty when it is not available
    [[nodiscard]] QString socket() const;
    [[nodiscard]] bool awaiting_desktop() const { return awaiting_desktop_; }

    static constexpr int kSocketPollMs = 250;
    static constexpr int kSocketWaitMs = 15'000;
    static constexpr int kRestartGraceMs = 3'000;
    static constexpr int kDesktopWaitMs = 45'000;

Q_SIGNALS:
    void shown();
    void closed();
    // the boot screen came or went: the VM started or stopped, or Windows came up or went away
    void availability_changed();

private:
    void open_window();
    void look_for_socket();
    void hand_over();

    QString title_;
    Hooks hooks_;
    QPointer<QWidget> window_;
    QTimer socket_poll_;
    QTimer restart_grace_;
    QTimer desktop_wait_;
    int socket_waited_ms_ = 0;
    bool running_ = false;
    bool online_ = false;
    bool awaiting_desktop_ = false;
};

}
