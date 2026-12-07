#pragma once

#include <QByteArray>
#include <QRect>
#include <QString>
#include <nlohmann/json_fwd.hpp>

namespace lsw::host::services::automation {

// An encoded picture of the guest's desktop, a window or the boot screen, and the area of the
// guest it shows: source is in desktop pixels, or boot screen pixels for the boot screen.
struct Screenshot {
    QByteArray data;
    QString format;
    int width = 0;
    int height = 0;
    QRect source;

    [[nodiscard]] QString mime_type() const;

    // format, width, height, x, y, source_width, source_height: the agent's own names.
    [[nodiscard]] nlohmann::json to_json() const;
};

}  // namespace lsw::host::services::automation
