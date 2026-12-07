#include "lsw/host/services/automation/guest_window.hpp"

#include <QFileInfo>

namespace lsw::host::services::automation {

namespace {

int number(const nlohmann::json& row, const char* key, const char* old_key) {
    for (const char* name : {key, old_key}) {
        if (const auto it = row.find(name); it != row.end() && it->is_number()) {
            return it->get<int>();
        }
    }
    return 0;
}

}  // namespace

std::optional<GuestWindow> GuestWindow::from_json(const nlohmann::json& row) {
    if (!row.is_object()) {
        return std::nullopt;
    }
    const auto hwnd = row.find("hwnd");
    if (hwnd == row.end() || !hwnd->is_number_integer() || hwnd->get<std::int64_t>() <= 0) {
        return std::nullopt;
    }
    GuestWindow window;
    window.hwnd = hwnd->get<std::uint64_t>();
    window.pid = row.value("pid", std::uint32_t{0});
    window.root_pid = row.value("root_pid", std::uint32_t{0});
    window.title = QString::fromStdString(row.value("title", std::string{}));
    window.exe_path = QString::fromStdString(row.value("exe_path", std::string{}));
    window.bounds = QRect(number(row, "x", "screen_x"), number(row, "y", "screen_y"),
                          number(row, "width", "client_w"), number(row, "height", "client_h"));
    if (row.contains("client_x") && row.contains("client_y")) {
        window.client_origin =
            QPoint(number(row, "client_x", "client_x"), number(row, "client_y", "client_y"));
    }
    window.minimized = row.value("minimized", false);
    window.maximized = row.value("maximized", false);
    if (const auto it = row.find("foreground"); it != row.end() && it->is_boolean()) {
        window.foreground = it->get<bool>();
    }
    window.row = row;
    return window;
}

nlohmann::json GuestWindow::to_json() const {
    nlohmann::json out = row;
    out["x"] = bounds.x();
    out["y"] = bounds.y();
    out["width"] = bounds.width();
    out["height"] = bounds.height();
    return out;
}

QString GuestWindow::label() const {
    QString text = QStringLiteral("\"%1\" (0x%2").arg(title, QString::number(hwnd, 16));
    if (!exe_path.isEmpty()) {
        text +=
            QStringLiteral(", ") +
            QFileInfo(QString(exe_path).replace(QLatin1Char('\\'), QLatin1Char('/'))).fileName();
    }
    return text + QLatin1Char(')');
}

}  // namespace lsw::host::services::automation
