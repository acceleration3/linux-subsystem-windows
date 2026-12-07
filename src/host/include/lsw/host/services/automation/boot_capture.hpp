#pragma once

#include "lsw/host/services/automation/outcome.hpp"
#include "lsw/host/services/automation/qmp_channel.hpp"

#include <QImage>

namespace lsw::host::services::automation {

// Reads the VM's boot screen (vm::BootDisplay) with QMP screendump: the firmware, the boot
// manager and Windows until its own display driver starts. Once Windows runs, the agent turns
// that monitor off, so the boot screen then keeps its last picture.
class BootCapture {
public:
    explicit BootCapture(QmpChannel& qmp) : qmp_(qmp) {}

    // detail: width and height. NoBootScreen when the running VM has no boot screen device.
    [[nodiscard]] Outcome capture(QImage* image);

private:
    QmpChannel& qmp_;
};

}  // namespace lsw::host::services::automation
