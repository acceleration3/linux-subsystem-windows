#include "lsw/host/services/automation/window_query.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>

namespace lsw::host::services::automation {

namespace {

QString file_name(const QString& path) {
    const qsizetype slash =
        std::max(path.lastIndexOf(QLatin1Char('\\')), path.lastIndexOf(QLatin1Char('/')));
    return path.mid(slash + 1);
}

QString without_exe(const QString& name) {
    return name.endsWith(QLatin1String(".exe"), Qt::CaseInsensitive) ? name.chopped(4) : name;
}

}  // namespace

const QStringList& WindowQuery::keys() {
    static const QStringList names{QStringLiteral("title"), QStringLiteral("title_regex"),
                                   QStringLiteral("exe"), QStringLiteral("pid"),
                                   QStringLiteral("hwnd")};
    return names;
}

std::optional<WindowQuery> WindowQuery::from_json(const nlohmann::json& object, QString* error) {
    const auto fail = [error](const QString& why) -> std::optional<WindowQuery> {
        *error = why;
        return std::nullopt;
    };
    if (!object.is_object()) {
        return fail(QStringLiteral("a window query is an object"));
    }
    WindowQuery query;
    for (const auto& [key, value] : object.items()) {
        const QString name = QString::fromStdString(key);
        if (!keys().contains(name)) {
            return fail(QStringLiteral("a window query has no %1 (it takes %2)")
                            .arg(name, keys().join(QStringLiteral(", "))));
        }
        if (name == QLatin1String("pid") || name == QLatin1String("hwnd")) {
            if (!value.is_number_integer() || value.get<std::int64_t>() <= 0) {
                return fail(QStringLiteral("%1 is a positive integer").arg(name));
            }
            if (name == QLatin1String("pid")) {
                query.pid_ = value.get<std::uint32_t>();
            } else {
                query.hwnd_ = value.get<std::uint64_t>();
            }
            continue;
        }
        if (!value.is_string() || value.get<std::string>().empty()) {
            return fail(QStringLiteral("%1 is a text that is not empty").arg(name));
        }
        const QString text = QString::fromStdString(value.get<std::string>());
        if (name == QLatin1String("title")) {
            query.title_ = text;
        } else if (name == QLatin1String("exe")) {
            query.exe_ = text;
        } else {
            QRegularExpression regex(text);
            if (!regex.isValid()) {
                return fail(QStringLiteral("title_regex %1 is not a regular expression: %2")
                                .arg(text, regex.errorString()));
            }
            query.title_regex_ = std::move(regex);
        }
    }
    return query;
}

bool WindowQuery::empty() const {
    return title_.isEmpty() && !title_regex_ && exe_.isEmpty() && !pid_ && !hwnd_;
}

bool WindowQuery::matches(const GuestWindow& window) const {
    if (hwnd_ && window.hwnd != *hwnd_) {
        return false;
    }
    if (pid_ && window.pid != *pid_ && window.root_pid != *pid_) {
        return false;
    }
    if (!title_.isEmpty() && !window.title.contains(title_, Qt::CaseInsensitive)) {
        return false;
    }
    if (title_regex_ && !title_regex_->match(window.title).hasMatch()) {
        return false;
    }
    if (exe_.isEmpty()) {
        return true;
    }
    if (exe_.contains(QLatin1Char('\\')) || exe_.contains(QLatin1Char('/'))) {
        QString wanted = exe_;
        return window.exe_path.contains(wanted.replace(QLatin1Char('/'), QLatin1Char('\\')),
                                        Qt::CaseInsensitive);
    }
    return without_exe(file_name(window.exe_path))
               .compare(without_exe(exe_), Qt::CaseInsensitive) == 0;
}

QString WindowQuery::describe() const {
    QStringList parts;
    if (hwnd_) {
        parts << QStringLiteral("hwnd 0x%1").arg(QString::number(*hwnd_, 16));
    }
    if (!title_.isEmpty()) {
        parts << QStringLiteral("title contains \"%1\"").arg(title_);
    }
    if (title_regex_) {
        parts << QStringLiteral("title matches /%1/").arg(title_regex_->pattern());
    }
    if (!exe_.isEmpty()) {
        parts << QStringLiteral("exe %1").arg(exe_);
    }
    if (pid_) {
        parts << QStringLiteral("pid %1").arg(*pid_);
    }
    return parts.isEmpty() ? QStringLiteral("any window") : parts.join(QStringLiteral(", "));
}

}  // namespace lsw::host::services::automation
