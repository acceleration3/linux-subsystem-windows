#pragma once

#include <QElapsedTimer>
#include <QImage>
#include <QList>
#include <QPointF>
#include <QMutex>
#include <QString>
#include <QTimer>
#include <QWidget>

#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

struct _rfbClient;

class QEnterEvent;
class QFocusEvent;
class QKeyEvent;
class QWheelEvent;
class QMouseEvent;
class QPainter;

namespace lsw::host::ui {
class VncView : public QWidget {
    Q_OBJECT
public:
    explicit VncView(QWidget* parent = nullptr);
    ~VncView() override;

    void connect_to(const QString& host, int port);
    // a VNC server on a unix socket (QEMU's `-vnc unix:PATH`)
    void connect_to_socket(const QString& path);

    // forwards the keyboard and the mouse to the VNC server while the view has focus
    void set_interactive(bool on);

    void disconnect();

    void set_preview(bool on);

    void clear();

    void play();
    void pause();

    [[nodiscard]] bool is_paused() const;
    [[nodiscard]] int port() const { return last_port_; }

Q_SIGNALS:
    void paused_changed(bool paused);

protected:
    void paintEvent(QPaintEvent* e) override;
    void enterEvent(QEnterEvent* e) override;
    void leaveEvent(QEvent* e) override;
    void mousePressEvent(QMouseEvent* e) override;
    void mouseReleaseEvent(QMouseEvent* e) override;
    void mouseMoveEvent(QMouseEvent* e) override;
    void wheelEvent(QWheelEvent* e) override;
    void keyPressEvent(QKeyEvent* e) override;
    void keyReleaseEvent(QKeyEvent* e) override;
    void focusOutEvent(QFocusEvent* e) override;

private:
    void open_session(bool pause_on_frame);
    void worker_loop();
    void resize_buffer(int w, int h);
    void frame_arrived(int session);
    void freeze_frame();
    void state_changed(bool was_paused);
    [[nodiscard]] bool has_target() const { return !last_host_.isEmpty() && (last_port_ > 0 || socket_); }
    void send_pointer(const QPointF& at, int buttons);
    void send_key(quint32 keysym, bool down);

    static void on_framebuffer_update_static(_rfbClient* c, int x, int y, int w, int h);
    static void on_finished_update_static(_rfbClient* c);
    static signed char on_malloc_framebuffer_static(_rfbClient* c);

    _rfbClient* client_ = nullptr;
    std::thread worker_;
    std::atomic<bool> stop_{false};
    // input waits here for the worker, the only thread that writes to the server
    struct Input {
        bool key = false;
        quint32 keysym = 0;
        bool down = false;
        int x = 0;
        int y = 0;
        int buttons = 0;
    };
    void queue_input(const Input& input);
    void send_queued();
    std::mutex input_mutex_;
    std::vector<Input> inputs_;
    int wake_fd_ = -1;

    QMutex image_mutex_;
    QImage image_;
    int fb_width_ = 0;
    int fb_height_ = 0;
    int content_w_ = 0;
    int content_h_ = 0;

    bool preview_ = false;
    bool hovered_ = false;
    bool streaming_ = false;
    std::atomic<bool> pause_on_frame_{false};
    int session_ = 0;
    QString last_host_;
    int last_port_ = -1;
    bool socket_ = false;
    bool interactive_ = false;
    int buttons_ = 0;
    QList<quint32> held_keys_;

    QTimer settle_timer_;
    QElapsedTimer first_frame_clock_;

    QImage frozen_;

    QTimer retry_timer_;
};

}
