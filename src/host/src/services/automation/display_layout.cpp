#include "lsw/host/services/automation/display_layout.hpp"

#include <nlohmann/json.hpp>

namespace lsw::host::services::automation {

namespace {

int number(const nlohmann::json& object, const char* key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_number() ? it->get<int>() : 0;
}

std::optional<QRect> rect_of(const nlohmann::json& object) {
    if (!object.is_object() || !object.contains("width") || !object.contains("height")) {
        return std::nullopt;
    }
    const QRect rect(number(object, "x"), number(object, "y"), number(object, "width"),
                     number(object, "height"));
    if (rect.width() <= 0 || rect.height() <= 0) {
        return std::nullopt;
    }
    return rect;
}

}  // namespace

std::optional<DisplayLayout> DisplayLayout::from_json(const nlohmann::json& body) {
    if (!body.is_object()) {
        return std::nullopt;
    }
    const auto desktop = rect_of(body.value("virtual", nlohmann::json::object()));
    if (!desktop) {
        return std::nullopt;
    }
    DisplayLayout layout;
    layout.desktop = *desktop;
    if (const auto it = body.find("screens"); it != body.end() && it->is_array()) {
        for (const auto& entry : *it) {
            const auto rect = rect_of(entry);
            if (!rect) {
                continue;
            }
            Screen screen;
            screen.name = QString::fromStdString(entry.value("name", std::string{}));
            screen.primary = entry.value("primary", false);
            screen.rect = *rect;
            screen.dpi = number(entry, "dpi");
            screen.scale_percent = number(entry, "scale_percent");
            screen.adapter = QString::fromStdString(entry.value("adapter", std::string{}));
            screen.basic_display = entry.value("basic_display", false);
            layout.screens.push_back(std::move(screen));
        }
    }
    if (const auto it = body.find("cursor");
        it != body.end() && it->is_object() && it->contains("x") && it->contains("y")) {
        layout.cursor = QPoint(number(*it, "x"), number(*it, "y"));
    }
    layout.input_desktop = QString::fromStdString(body.value("input_desktop", std::string{}));
    return layout;
}

}  // namespace lsw::host::services::automation
