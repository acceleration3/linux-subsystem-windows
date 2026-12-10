#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QTimer>
#include <chrono>
#include <functional>

namespace lsw::host::manager {

class GuestStop : public QObject {
    Q_OBJECT
public:
    struct Host {
        std::function<bool()> guest_running;
        std::function<void()> press_power_button;
        std::function<void()> power_off;
        std::function<qint64()> withheld_kib;
    };

    static constexpr std::chrono::milliseconds kGuestWait{180000};
    static constexpr std::chrono::milliseconds kPressAgain{30000};
    static constexpr std::chrono::milliseconds kGuestPoll{1000};
    static constexpr std::chrono::milliseconds kWaitPerWithheldGib{20000};

    explicit GuestStop(Host host, QObject* parent = nullptr,
                       std::chrono::milliseconds guest_wait = kGuestWait,
                       std::chrono::milliseconds press_again = kPressAgain,
                       std::chrono::milliseconds guest_poll = kGuestPoll);

    [[nodiscard]] bool stopping() const noexcept { return stopping_; }

    [[nodiscard]] qint64 withheld_kib() const noexcept { return withheld_kib_; }

    [[nodiscard]] std::chrono::milliseconds deadline() const noexcept { return deadline_; }

    void request();

Q_SIGNALS:
    void stopping_changed(bool stopping);
    void stopped(bool forced);

private:
    void poll();
    void power_off();
    void finish();

    Host host_;
    std::chrono::milliseconds guest_wait_;
    std::chrono::milliseconds deadline_{0};
    qint64 withheld_kib_ = 0;
    std::chrono::milliseconds press_again_;
    QTimer poll_;
    QElapsedTimer clock_;
    QElapsedTimer pressed_;
    bool stopping_ = false;
    bool forced_ = false;
};

}  // namespace lsw::host::manager
