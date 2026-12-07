#pragma once

#include "lsw/host/services/automation/guest_window.hpp"

#include <QRegularExpression>
#include <QString>
#include <QStringList>
#include <cstdint>
#include <nlohmann/json_fwd.hpp>
#include <optional>

namespace lsw::host::services::automation {

// Which windows a caller means: every condition given must hold. title is a substring of the
// title in any case, title_regex a regular expression searched in it, exe the executable's file
// name (with or without .exe, any case) or, with a slash or backslash in it, part of its path,
// pid the process or the process that launched it, hwnd the window itself.
class WindowQuery {
public:
    [[nodiscard]] static std::optional<WindowQuery> from_json(const nlohmann::json& object,
                                                              QString* error);

    // The keys from_json reads.
    [[nodiscard]] static const QStringList& keys();

    [[nodiscard]] bool matches(const GuestWindow& window) const;

    [[nodiscard]] bool empty() const;

    // title contains "Notepad", exe notepad.exe
    [[nodiscard]] QString describe() const;

private:
    QString title_;
    std::optional<QRegularExpression> title_regex_;
    QString exe_;
    std::optional<std::uint32_t> pid_;
    std::optional<std::uint64_t> hwnd_;
};

}  // namespace lsw::host::services::automation
