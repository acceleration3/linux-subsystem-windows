#include "lsw/host/services/automation/macro.hpp"

#include "lsw/host/services/automation/action_specs.hpp"

#include <QRegularExpression>
#include <QSet>

namespace lsw::host::services::automation {

namespace {

using nlohmann::json;

constexpr std::int64_t kLongestStepMs = 3600000;

bool integral(const json& value) {
    return value.is_number_integer() ||
           (value.is_number_float() &&
            value.get<double>() ==
                static_cast<double>(static_cast<std::int64_t>(value.get<double>())));
}

// Reads an integer step field from 0 to most; why says what is wrong.
std::optional<std::int64_t> bounded(const json& step, const char* key, std::int64_t most,
                                    QString* why) {
    const auto it = step.find(key);
    if (it == step.end()) {
        return std::nullopt;
    }
    if (!integral(*it)) {
        *why = QStringLiteral("%1 is an integer").arg(QLatin1String(key));
        return std::nullopt;
    }
    const auto value = it->is_number_integer() ? it->get<std::int64_t>()
                                               : static_cast<std::int64_t>(it->get<double>());
    if (value < 0 || value > most) {
        *why = QStringLiteral("%1 is from 0 to %2").arg(QLatin1String(key)).arg(most);
        return std::nullopt;
    }
    return value;
}

std::optional<bool> flag(const json& object, const char* key, QString* why) {
    const auto it = object.find(key);
    if (it == object.end()) {
        return std::nullopt;
    }
    if (!it->is_boolean()) {
        *why = QStringLiteral("%1 is true or false").arg(QLatin1String(key));
        return std::nullopt;
    }
    return it->get<bool>();
}

}  // namespace

const QStringList& Macro::step_fields() {
    static const QStringList fields{
        QStringLiteral("action"),         QStringLiteral("timeout_ms"),
        QStringLiteral("retries"),        QStringLiteral("retry_delay_ms"),
        QStringLiteral("delay_after_ms"), QStringLiteral("as"),
        QStringLiteral("stop_on_error"),  QStringLiteral("screenshot_on_error"),
        QStringLiteral("comment"),
    };
    return fields;
}

std::optional<Macro> Macro::parse(const json& document, QString* error) {
    const auto fail = [error](const QString& why) -> std::optional<Macro> {
        *error = why;
        return std::nullopt;
    };
    Macro macro;
    const json* steps = &document;
    if (document.is_object()) {
        static const QStringList top{QStringLiteral("steps"), QStringLiteral("stop_on_error"),
                                     QStringLiteral("screenshot_on_error"),
                                     QStringLiteral("output_dir"), QStringLiteral("comment")};
        for (const auto& [key, value] : document.items()) {
            if (!top.contains(QString::fromStdString(key))) {
                return fail(QStringLiteral("a macro has no field %1 (it takes %2)")
                                .arg(QString::fromStdString(key), top.join(QStringLiteral(", "))));
            }
        }
        QString why;
        macro.stop_on_error = flag(document, "stop_on_error", &why).value_or(true);
        macro.screenshot_on_error = flag(document, "screenshot_on_error", &why).value_or(false);
        if (const auto it = document.find("output_dir"); it != document.end()) {
            if (!it->is_string()) {
                why = QStringLiteral("output_dir is a text");
            } else {
                macro.output_dir = QString::fromStdString(it->get<std::string>());
            }
        }
        if (!why.isEmpty()) {
            return fail(QStringLiteral("the macro's %1").arg(why));
        }
        if (!document.contains("steps")) {
            return fail(QStringLiteral("a macro object needs steps: a list of steps"));
        }
        steps = &document["steps"];
    }
    if (!steps->is_array()) {
        return fail(QStringLiteral("a macro is a list of steps, or an object with steps"));
    }
    if (steps->empty()) {
        return fail(QStringLiteral("the macro has no steps"));
    }
    static const QRegularExpression name_pattern(QStringLiteral("^[A-Za-z_][A-Za-z0-9_]*$"));
    QSet<QString> captures;
    int index = 0;
    for (const auto& entry : *steps) {
        ++index;
        const auto step_fail = [&](const QString& action, const QString& why) {
            return fail(action.isEmpty()
                            ? QStringLiteral("step %1: %2").arg(index).arg(why)
                            : QStringLiteral("step %1 (%2): %3").arg(index).arg(action, why));
        };
        if (!entry.is_object()) {
            return step_fail({}, QStringLiteral("a step is an object with an action"));
        }
        const auto action_it = entry.find("action");
        if (action_it == entry.end() || !action_it->is_string()) {
            return step_fail({}, QStringLiteral("needs an action"));
        }
        Step step;
        step.index = index;
        step.action = QString::fromStdString(action_it->get<std::string>());
        for (const auto& [key, value] : entry.items()) {
            if (!step_fields().contains(QString::fromStdString(key)) ||
                (key == "timeout_ms" && step.action == QLatin1String("wait_window"))) {
                step.args[key] = value;
            }
        }
        QString why;
        if (step.action != QLatin1String("wait_window")) {
            if (const auto timeout = bounded(entry, "timeout_ms", kLongestStepMs, &why)) {
                step.timeout = std::chrono::milliseconds(*timeout);
            }
        }
        step.retries = static_cast<int>(bounded(entry, "retries", 100, &why).value_or(0));
        if (const auto delay = bounded(entry, "retry_delay_ms", kLongestStepMs, &why)) {
            step.retry_delay = std::chrono::milliseconds(*delay);
        }
        if (const auto delay = bounded(entry, "delay_after_ms", kLongestStepMs, &why)) {
            step.delay_after = std::chrono::milliseconds(*delay);
        }
        step.stop_on_error = flag(entry, "stop_on_error", &why);
        step.screenshot_on_error = flag(entry, "screenshot_on_error", &why);
        if (const auto it = entry.find("comment"); it != entry.end() && !it->is_string()) {
            why = QStringLiteral("comment is a text");
        }
        if (const auto it = entry.find("as"); it != entry.end()) {
            if (!it->is_string() ||
                !name_pattern.match(QString::fromStdString(it->get<std::string>())).hasMatch()) {
                why = QStringLiteral("as is a name of letters, digits and _");
            } else {
                step.as = QString::fromStdString(it->get<std::string>());
            }
        }
        if (!why.isEmpty()) {
            return step_fail(step.action, why);
        }
        if (const QString wrong = ActionSpecs::validate_step(step.action, step.args, captures);
            !wrong.isEmpty()) {
            return step_fail(ActionSpecs::find(step.action) != nullptr ? step.action : QString{},
                             wrong);
        }
        if (!step.as.isEmpty()) {
            captures.insert(step.as);
        }
        macro.steps.push_back(std::move(step));
    }
    return macro;
}

QString Macro::reference() {
    return QStringLiteral(
               "A macro is a JSON list of steps, or {\"steps\": [...], \"stop_on_error\": true, "
               "\"screenshot_on_error\": false, \"output_dir\": \"...\"}. Each step is "
               "{\"action\": <name>, its fields}. Every step also takes:\n"
               "  timeout_ms: how long its RPCs and waits may take (wait_window's own "
               "timeout_ms).\n"
               "  retries: run it again this many times when it fails (not when it is invalid), "
               "retry_delay_ms (500) apart.\n"
               "  delay_after_ms: pause after it succeeds.\n"
               "  as: a name for what it found, which later steps use as \"$name\": a window "
               "(find_windows' first, wait_window's, assert_window's), launch's pid, "
               "clipboard_get's or uia_get_text's text, or any step's detail. \"window\": "
               "\"$name\" takes its hwnd, another field its value of the same name (\"pid\": "
               "\"$app\"), and \"$name.field\" any field of it. A text that starts with $ is "
               "written $$.\n"
               "  stop_on_error (true): whether the macro stops at this step's failure.\n"
               "  screenshot_on_error (false): capture the desktop into output_dir when it fails.\n"
               "  comment: ignored.\n"
               "The whole macro is checked before it runs: an unknown action or field, a wrong "
               "value or an unknown $name is an error naming the step. The result lists each "
               "step run: index, action, ok, ms, attempts, detail or error, and screenshot, the "
               "file a screenshot step or a failure wrote. Relative save paths are in "
               "output_dir, by default a new folder under ~/.cache/lsw/automation/macros.\n\n"
               "Actions:\n") +
           ActionSpecs::reference();
}

}  // namespace lsw::host::services::automation
