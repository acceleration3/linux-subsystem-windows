#pragma once

#include "lsw/host/services/automation/display_layout.hpp"

#include <QPoint>
#include <QRect>

namespace lsw::host::services::automation {

// Where the VM's USB tablet points. QEMU sends its two absolute axes as 0..32767 and the guest
// spreads that range over one rectangle of its pixels, linearly; a pixel is sent as the axis
// value of its centre, so rounding on the guest's side lands on it.
//
// Which rectangle Windows spreads a HID tablet over is assumed, not proven: the whole virtual
// desktop (over_desktop). If the pointer ends elsewhere on a VM with several monitors, this is
// the one place to change.
class TabletMapping {
public:
    static constexpr int kRange = 32768;

    explicit TabletMapping(QRect span) : span_(span) {}

    [[nodiscard]] static TabletMapping over_desktop(const DisplayLayout& layout);

    [[nodiscard]] QRect span() const noexcept { return span_; }

    [[nodiscard]] bool contains(QPoint pixel) const { return span_.contains(pixel); }

    [[nodiscard]] QPoint to_tablet(QPoint pixel) const;

    // The pixel a tablet position lands on.
    [[nodiscard]] QPoint to_pixel(QPoint tablet) const;

private:
    QRect span_;
};

}  // namespace lsw::host::services::automation
