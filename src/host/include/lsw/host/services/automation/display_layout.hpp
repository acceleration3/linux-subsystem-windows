#pragma once

#include <QPoint>
#include <QRect>
#include <QString>
#include <QVector>
#include <nlohmann/json_fwd.hpp>
#include <optional>

namespace lsw::host::services::automation {

// The agent's display_layout: Windows' virtual desktop and its monitors in desktop pixels,
// where the pointer is, and the desktop that takes input ("Winlogon" while UAC or the lock
// screen is up).
struct DisplayLayout {
    struct Screen {
        QString name;
        bool primary = false;
        QRect rect;
        int dpi = 0;
        int scale_percent = 0;
        QString adapter;
        bool basic_display = false;
    };

    QRect desktop;
    QVector<Screen> screens;
    std::optional<QPoint> cursor;
    QString input_desktop;

    // nullopt when the body has no virtual desktop of a usable size.
    [[nodiscard]] static std::optional<DisplayLayout> from_json(const nlohmann::json& body);
};

}  // namespace lsw::host::services::automation
