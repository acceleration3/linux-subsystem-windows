#include "lsw/host/services/automation/tablet_mapping.hpp"

#include <algorithm>

namespace lsw::host::services::automation {

namespace {

int axis_of(int offset, int extent) {
    if (extent <= 0) {
        return 0;
    }
    const long long value = (static_cast<long long>(offset) * 2 + 1) * TabletMapping::kRange /
                            (static_cast<long long>(extent) * 2);
    return static_cast<int>(std::clamp<long long>(value, 0, TabletMapping::kRange - 1));
}

int pixel_of(int value, int extent) {
    return static_cast<int>(static_cast<long long>(value) * extent / TabletMapping::kRange);
}

}  // namespace

TabletMapping TabletMapping::over_desktop(const DisplayLayout& layout) {
    return TabletMapping(layout.desktop);
}

QPoint TabletMapping::to_tablet(QPoint pixel) const {
    return {axis_of(pixel.x() - span_.x(), span_.width()),
            axis_of(pixel.y() - span_.y(), span_.height())};
}

QPoint TabletMapping::to_pixel(QPoint tablet) const {
    return {span_.x() + pixel_of(tablet.x(), span_.width()),
            span_.y() + pixel_of(tablet.y(), span_.height())};
}

}  // namespace lsw::host::services::automation
