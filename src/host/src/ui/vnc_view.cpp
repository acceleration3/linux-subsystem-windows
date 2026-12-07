#include "lsw/host/ui/vnc_view.hpp"

#include "lsw/base/log.hpp"
#include "lsw/host/ui/play_badge.hpp"
#include "lsw/host/ui/vnc_keysym.hpp"
#include "lsw/host/ui/theme.hpp"

#include <QCursor>
#include <QEnterEvent>
#include <QFocusEvent>
#include <QKeyEvent>
#include <QWheelEvent>
#include <QEvent>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPainter>
#include <rfb/rfbclient.h>
#include <poll.h>
#include <pthread.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace lsw::host::ui {

namespace {
constexpr int kClientDataSlot = 0;
constexpr int kRetryMs = 2000;

constexpr int kSettleMs = 500;
constexpr int kSettleCapMs = 3000;

constexpr const char* kPlaceholder = "#2b2f36";
const QColor kPausedDim{13, 15, 20, 115};
const QColor kHoverDim{13, 15, 20, 70};

QRect fit(QSize size, const QRect& area) {
    const QSize target = size.scaled(area.size(), Qt::KeepAspectRatio);
    return {area.x() + (area.width() - target.width()) / 2,
            area.y() + (area.height() - target.height()) / 2, target.width(), target.height()};
}
}

VncView::VncView(QWidget* parent) : QWidget(parent) {
    wake_fd_ = ::eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    setAttribute(Qt::WA_OpaquePaintEvent);
    setMinimumHeight(360);
    setStyleSheet("background-color: black;");
    retry_timer_.setSingleShot(true);
    settle_timer_.setSingleShot(true);
    QObject::connect(&settle_timer_, &QTimer::timeout, this, [this] {
        if (streaming_ && pause_on_frame_.load()) {
            pause();
        }
    });
    QObject::connect(&retry_timer_, &QTimer::timeout, this, [this] {
        if (streaming_ && has_target()) {
            open_session(pause_on_frame_.load());
        }
    });
}

VncView::~VncView() {
    disconnect();
    if (wake_fd_ >= 0) {
        ::close(wake_fd_);
    }
}

void VncView::set_preview(bool on) {
    const bool was_paused = is_paused();
    preview_ = on;
    state_changed(was_paused);
}

bool VncView::is_paused() const {
    return preview_ && has_target() && (!streaming_ || pause_on_frame_.load());
}

void VncView::state_changed(bool was_paused) {
    const bool paused = is_paused();
    setCursor(preview_ && has_target() ? Qt::PointingHandCursor : Qt::ArrowCursor);
    update();
    if (paused != was_paused) {
        Q_EMIT paused_changed(paused);
    }
}

void VncView::connect_to(const QString& host, int port) {
    const bool was_paused = is_paused();
    last_host_ = host;
    last_port_ = port;
    socket_ = false;
    frozen_ = QImage();
    open_session(preview_);
    state_changed(was_paused);
}

void VncView::connect_to_socket(const QString& path) {
    const bool was_paused = is_paused();
    last_host_ = path;
    last_port_ = 0;
    socket_ = true;
    frozen_ = QImage();
    open_session(preview_);
    state_changed(was_paused);
}

void VncView::set_interactive(bool on) {
    interactive_ = on;
    setFocusPolicy(on ? Qt::StrongFocus : Qt::NoFocus);
    setMouseTracking(on);
}

void VncView::clear() {
    const bool was_paused = is_paused();
    streaming_ = false;
    pause_on_frame_.store(false);
    retry_timer_.stop();
    settle_timer_.stop();
    disconnect();
    last_host_.clear();
    last_port_ = -1;
    socket_ = false;
    frozen_ = QImage();
    {
        QMutexLocker lock(&image_mutex_);
        image_ = QImage();
        fb_width_ = 0;
        fb_height_ = 0;
        content_w_ = 0;
        content_h_ = 0;
    }
    state_changed(was_paused);
}

void VncView::play() {
    if (!has_target()) {
        return;
    }
    const bool was_paused = is_paused();
    if (streaming_ && pause_on_frame_.load()) {
        pause_on_frame_.store(false);
        settle_timer_.stop();
    } else if (!streaming_) {
        open_session(false);
    }
    state_changed(was_paused);
}

void VncView::pause() {
    const bool was_paused = is_paused();
    streaming_ = false;
    pause_on_frame_.store(false);
    retry_timer_.stop();
    settle_timer_.stop();
    disconnect();
    freeze_frame();
    state_changed(was_paused);
}

void VncView::freeze_frame() {
    QImage frame;
    {
        QMutexLocker lock(&image_mutex_);
        if (image_.isNull() || content_w_ == 0 || content_h_ == 0) {
            return;
        }
        frame = image_.copy(0, 0, content_w_, content_h_);
    }
    frozen_ = frame.convertToFormat(QImage::Format_Grayscale8)
                  .convertToFormat(QImage::Format_RGB32);
    QPainter p{&frozen_};
    p.fillRect(frozen_.rect(), kPausedDim);
}

void VncView::enterEvent(QEnterEvent* e) {
    QWidget::enterEvent(e);
    hovered_ = true;
    if (preview_) {
        update();
    }
}

void VncView::leaveEvent(QEvent* e) {
    QWidget::leaveEvent(e);
    hovered_ = false;
    if (preview_) {
        update();
    }
}

namespace {
int rfb_buttons(Qt::MouseButtons buttons) {
    int mask = 0;
    if (buttons & Qt::LeftButton) {
        mask |= rfbButton1Mask;
    }
    if (buttons & Qt::MiddleButton) {
        mask |= rfbButton2Mask;
    }
    if (buttons & Qt::RightButton) {
        mask |= rfbButton3Mask;
    }
    return mask;
}
}

void VncView::send_pointer(const QPointF& at, int buttons) {
    int w = 0;
    int h = 0;
    {
        QMutexLocker lock(&image_mutex_);
        w = content_w_;
        h = content_h_;
    }
    if (client_ == nullptr || w <= 0 || h <= 0) {
        return;
    }
    const QRect area = fit(QSize(w, h), rect());
    if (area.width() <= 0 || area.height() <= 0) {
        return;
    }
    Input input;
    input.x = std::clamp(static_cast<int>((at.x() - area.x()) * w / area.width()), 0, w - 1);
    input.y = std::clamp(static_cast<int>((at.y() - area.y()) * h / area.height()), 0, h - 1);
    input.buttons = buttons;
    queue_input(input);
}

void VncView::queue_input(const Input& input) {
    {
        std::lock_guard lock(input_mutex_);
        inputs_.push_back(input);
    }
    const std::uint64_t one = 1;
    if (wake_fd_ >= 0) {
        [[maybe_unused]] const ssize_t put = ::write(wake_fd_, &one, sizeof one);
    }
}

void VncView::send_queued() {
    std::vector<Input> pending;
    {
        std::lock_guard lock(input_mutex_);
        pending.swap(inputs_);
    }
    for (const Input& input : pending) {
        if (input.key) {
            ::SendKeyEvent(client_, input.keysym, input.down ? TRUE : FALSE);
        } else {
            ::SendPointerEvent(client_, input.x, input.y, input.buttons);
        }
    }
}

void VncView::send_key(quint32 keysym, bool down) {
    if (client_ == nullptr || keysym == 0) {
        return;
    }
    if (down) {
        held_keys_.append(keysym);
    } else {
        held_keys_.removeOne(keysym);
    }
    Input input;
    input.key = true;
    input.keysym = keysym;
    input.down = down;
    queue_input(input);
}

void VncView::mouseMoveEvent(QMouseEvent* e) {
    if (interactive_ && !preview_) {
        send_pointer(e->position(), buttons_);
        e->accept();
        return;
    }
    QWidget::mouseMoveEvent(e);
}

void VncView::wheelEvent(QWheelEvent* e) {
    if (!interactive_ || preview_) {
        QWidget::wheelEvent(e);
        return;
    }
    const int dy = e->angleDelta().y();
    const int dx = e->angleDelta().x();
    const int bit = dy > 0 ? rfbWheelUpMask : dy < 0 ? rfbWheelDownMask : dx > 0 ? (1 << 5) : dx < 0 ? (1 << 6) : 0;
    if (bit != 0) {
        send_pointer(e->position(), buttons_ | bit);
        send_pointer(e->position(), buttons_);
    }
    e->accept();
}

void VncView::keyPressEvent(QKeyEvent* e) {
    if (!interactive_ || preview_) {
        QWidget::keyPressEvent(e);
        return;
    }
    send_key(VncKeysym::of(e->key(), e->nativeVirtualKey(), e->text()), true);
    e->accept();
}

void VncView::keyReleaseEvent(QKeyEvent* e) {
    if (!interactive_ || preview_) {
        QWidget::keyReleaseEvent(e);
        return;
    }
    if (!e->isAutoRepeat()) {
        send_key(VncKeysym::of(e->key(), e->nativeVirtualKey(), e->text()), false);
    }
    e->accept();
}

void VncView::focusOutEvent(QFocusEvent* e) {
    // a key held when the focus leaves would stay down in the guest
    const QList<quint32> held = held_keys_;
    for (const quint32 keysym : held) {
        send_key(keysym, false);
    }
    if (buttons_ != 0 && client_ != nullptr) {
        buttons_ = 0;
        send_pointer(mapFromGlobal(QCursor::pos()), 0);
    }
    QWidget::focusOutEvent(e);
}

void VncView::mousePressEvent(QMouseEvent* e) {
    if (interactive_ && !preview_) {
        setFocus(Qt::MouseFocusReason);
        buttons_ = rfb_buttons(e->buttons());
        send_pointer(e->position(), buttons_);
        e->accept();
        return;
    }
    if (preview_ && e->button() == Qt::LeftButton) {
        e->accept();
        return;
    }
    QWidget::mousePressEvent(e);
}

void VncView::mouseReleaseEvent(QMouseEvent* e) {
    if (interactive_ && !preview_) {
        buttons_ = rfb_buttons(e->buttons());
        send_pointer(e->position(), buttons_);
        e->accept();
        return;
    }
    if (!preview_ || e->button() != Qt::LeftButton || !has_target()
        || !rect().contains(e->position().toPoint())) {
        QWidget::mouseReleaseEvent(e);
        return;
    }
    if (is_paused()) {
        play();
    } else {
        pause();
    }
}

void VncView::open_session(bool pause_on_frame) {
    disconnect();
    const auto& host = last_host_;
    const int port = last_port_;
    streaming_ = true;
    pause_on_frame_.store(pause_on_frame);
    settle_timer_.stop();
    first_frame_clock_.invalidate();
    ++session_;
    {
        QMutexLocker lock(&image_mutex_);
        image_ = QImage();
        fb_width_ = 0;
        fb_height_ = 0;
        content_w_ = 0;
        content_h_ = 0;
    }

    client_ = ::rfbGetClient(8, 3, 4);
    if (client_ == nullptr) {
        LSW_ERROR("rfbGetClient returned null");
        return;
    }
    ::rfbClientSetClientData(client_, reinterpret_cast<void*>(kClientDataSlot), this);
    client_->GotFrameBufferUpdate = &VncView::on_framebuffer_update_static;
    client_->FinishedFrameBufferUpdate = &VncView::on_finished_update_static;
    client_->MallocFrameBuffer = &VncView::on_malloc_framebuffer_static;
    client_->serverHost = ::strdup(host.toUtf8().constData());
    client_->serverPort = port;
    client_->appData.useRemoteCursor = FALSE;
    client_->canHandleNewFBSize = TRUE;

    int argc = 0;
    if (::rfbInitClient(client_, &argc, nullptr) == FALSE) {
        LSW_ERROR("rfbInitClient failed for vnc {}:{}", host.toStdString(), port);
        client_ = nullptr;
        if (streaming_) {
            retry_timer_.start(kRetryMs);
        }
        return;
    }
    retry_timer_.stop();
    stop_.store(false);
    worker_ = std::thread([this] { worker_loop(); });
}

void VncView::disconnect() {
    if (worker_.joinable()) {
        stop_.store(true);
        worker_.join();
    }
    if (client_ != nullptr) {
        ::rfbClientCleanup(client_);
        client_ = nullptr;
    }
    std::lock_guard lock(input_mutex_);
    inputs_.clear();
}

void VncView::worker_loop() {
    const auto schedule_retry = [this] {
        QMetaObject::invokeMethod(
            this,
            [this] {
                if (streaming_ && !retry_timer_.isActive()) {
                    retry_timer_.start(kRetryMs);
                }
            },
            Qt::QueuedConnection);
    };
    // a server that went away makes a write raise SIGPIPE in the writing thread, which is only ever this one
    sigset_t pipe;
    sigemptyset(&pipe);
    sigaddset(&pipe, SIGPIPE);
    pthread_sigmask(SIG_BLOCK, &pipe, nullptr);
    while (!stop_.load()) {
        send_queued();
        if (client_->buffered == 0) {
            pollfd fds[2] = {{client_->sock, POLLIN, 0}, {wake_fd_, POLLIN, 0}};
            const int n = ::poll(fds, wake_fd_ >= 0 ? 2 : 1, 100);
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n < 0 || (fds[0].revents & (POLLERR | POLLNVAL)) != 0) {
                LSW_WARN("vnc poll failed; ending worker");
                schedule_retry();
                return;
            }
            if ((fds[1].revents & POLLIN) != 0) {
                std::uint64_t count = 0;
                [[maybe_unused]] const ssize_t got = ::read(wake_fd_, &count, sizeof count);
            }
            if ((fds[0].revents & (POLLIN | POLLHUP)) == 0) {
                continue;
            }
        }
        if (::HandleRFBServerMessage(client_) == FALSE) {
            LSW_WARN("vnc HandleRFBServerMessage failed; ending worker");
            schedule_retry();
            return;
        }
    }
}

signed char VncView::on_malloc_framebuffer_static(_rfbClient* c) {
    auto* self = static_cast<VncView*>(
        ::rfbClientGetClientData(c, reinterpret_cast<void*>(kClientDataSlot)));
    if (self == nullptr) {
        return FALSE;
    }
    constexpr int kMaxW = 2560;
    constexpr int kMaxH = 1600;
    const int w = std::max(c->width, kMaxW);
    const int h = std::max(c->height, kMaxH);
    c->width = w;
    c->height = h;
    const auto line = std::string{"vnc MallocFrameBuffer server="} + std::to_string(c->width)
                      + "x" + std::to_string(c->height) + " (allocated " + std::to_string(w) + "x"
                      + std::to_string(h) + ", bpp=" + std::to_string(c->format.bitsPerPixel) + ")";
    LSW_INFO("{}", line);
    self->resize_buffer(w, h);
    c->frameBuffer = self->image_.bits();
    return TRUE;
}

void VncView::resize_buffer(int w, int h) {
    QMutexLocker lock(&image_mutex_);
    fb_width_ = w;
    fb_height_ = h;
    content_w_ = 0;
    content_h_ = 0;
    image_ = QImage(w, h, QImage::Format_RGBX8888);
    image_.fill(Qt::black);
    if (client_ != nullptr) {
        client_->frameBuffer = image_.bits();
    }
}

void VncView::on_framebuffer_update_static(_rfbClient* c, int x, int y, int w, int h) {
    auto* self = static_cast<VncView*>(
        ::rfbClientGetClientData(c, reinterpret_cast<void*>(kClientDataSlot)));
    if (self == nullptr) {
        return;
    }
    {
        QMutexLocker lock(&self->image_mutex_);
        self->content_w_ = std::max(self->content_w_, x + w);
        self->content_h_ = std::max(self->content_h_, y + h);
    }
    QMetaObject::invokeMethod(self, [self] { self->update(); }, Qt::QueuedConnection);
}

void VncView::on_finished_update_static(_rfbClient* c) {
    auto* self = static_cast<VncView*>(
        ::rfbClientGetClientData(c, reinterpret_cast<void*>(kClientDataSlot)));
    if (self == nullptr || !self->pause_on_frame_.load()) {
        return;
    }
    {
        QMutexLocker lock(&self->image_mutex_);
        if (self->content_w_ == 0 || self->content_h_ == 0) {
            return;
        }
    }
    const int session = self->session_;
    QMetaObject::invokeMethod(
        self, [self, session] { self->frame_arrived(session); }, Qt::QueuedConnection);
}

void VncView::frame_arrived(int session) {
    if (session != session_ || !streaming_ || !pause_on_frame_.load()) {
        return;
    }
    if (!first_frame_clock_.isValid()) {
        first_frame_clock_.start();
    }
    if (first_frame_clock_.elapsed() >= kSettleCapMs) {
        pause();
        return;
    }
    settle_timer_.start(kSettleMs);
}

void VncView::paintEvent(QPaintEvent* ) {
    QPainter p{this};
    const bool paused = is_paused();
    bool drew = false;
    if (!paused) {
        QMutexLocker lock(&image_mutex_);
        if (!image_.isNull() && content_w_ > 0 && content_h_ > 0) {
            const QRect src{0, 0, content_w_, content_h_};
            p.fillRect(rect(), Qt::black);
            p.drawImage(fit(src.size(), rect()), image_, src);
            drew = true;
        }
    }
    if (!drew && preview_ && !frozen_.isNull() && has_target()) {
        p.fillRect(rect(), Qt::black);
        p.drawImage(fit(frozen_.size(), rect()), frozen_);
        drew = true;
    }
    if (!drew) {
        p.fillRect(rect(), preview_ ? Theme::color(kPlaceholder) : QColor(Qt::black));
    }
    if (!preview_ || !has_target()) {
        return;
    }
    if (paused) {
        PlayBadge{true, hovered_}.paint(p, rect());
    } else if (hovered_) {
        p.fillRect(rect(), kHoverDim);
        PlayBadge{false, false}.paint(p, rect());
    }
}

}
