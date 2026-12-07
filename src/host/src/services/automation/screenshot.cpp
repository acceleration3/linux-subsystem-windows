#include "lsw/host/services/automation/screenshot.hpp"

#include <nlohmann/json.hpp>

namespace lsw::host::services::automation {

QString Screenshot::mime_type() const {
    return format == QLatin1String("jpeg") ? QStringLiteral("image/jpeg")
                                           : QStringLiteral("image/png");
}

nlohmann::json Screenshot::to_json() const {
    return {{"format", format.toStdString()},
            {"width", width},
            {"height", height},
            {"x", source.x()},
            {"y", source.y()},
            {"source_width", source.width()},
            {"source_height", source.height()},
            {"bytes", data.size()}};
}

}  // namespace lsw::host::services::automation
