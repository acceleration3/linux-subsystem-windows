#include "lsw/host/manager/guest_stop.hpp"

#include "lsw/base/log.hpp"

#include <algorithm>
#include <utility>

namespace lsw::host::manager {

GuestStop::GuestStop(Host host, QObject* parent, std::chrono::milliseconds guest_wait,
                     std::chrono::milliseconds press_again, std::chrono::milliseconds guest_poll)
    : QObject(parent), host_(std::move(host)), guest_wait_(guest_wait), press_again_(press_again) {
    poll_.setInterval(guest_poll);
    connect(&poll_, &QTimer::timeout, this, &GuestStop::poll);
}

void GuestStop::request() {
    if (stopping_) {
        LSW_WARN("stop: asked again while Windows is still shutting down; powering the guest off");
        power_off();
        return;
    }
    if (!host_.guest_running()) {
        return;
    }
    constexpr qint64 kKibPerGib = 1024 * 1024;
    withheld_kib_ = host_.withheld_kib ? std::max<qint64>(0, host_.withheld_kib()) : 0;
    deadline_ = guest_wait_ + kWaitPerWithheldGib * ((withheld_kib_ + kKibPerGib - 1) / kKibPerGib);
    LSW_INFO("stop: asking Windows to shut down; it takes back {} MiB the host was lent first, "
             "and is powered off after {} s",
             withheld_kib_ / 1024, deadline_.count() / 1000);
    stopping_ = true;
    forced_ = false;
    host_.press_power_button();
    clock_.start();
    pressed_.start();
    poll_.start();
    Q_EMIT stopping_changed(true);
}

void GuestStop::poll() {
    if (!host_.guest_running()) {
        finish();
        return;
    }
    if (forced_) {
        host_.power_off();
        return;
    }
    if (clock_.elapsed() >= deadline_.count()) {
        LSW_WARN("stop: Windows did not shut down within {} s; powering the guest off",
                 deadline_.count() / 1000);
        power_off();
        return;
    }
    if (pressed_.elapsed() >= press_again_.count()) {
        host_.press_power_button();
        pressed_.start();
    }
}

void GuestStop::power_off() {
    forced_ = true;
    host_.power_off();
    if (!host_.guest_running()) {
        finish();
    }
}

void GuestStop::finish() {
    poll_.stop();
    stopping_ = false;
    Q_EMIT stopping_changed(false);
    Q_EMIT stopped(forced_);
}

}  // namespace lsw::host::manager
