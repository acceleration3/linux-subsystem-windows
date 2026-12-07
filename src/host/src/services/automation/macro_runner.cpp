#include "lsw/host/services/automation/macro_runner.hpp"

#include "lsw/base/log.hpp"
#include "lsw/host/services/automation/action_specs.hpp"

#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>

namespace lsw::host::services::automation {

namespace {

using Failure = Outcome::Failure;
using nlohmann::json;

// What "as" keeps of a step: the window it found, else its detail.
json capture_of(const json& detail) {
    if (const auto it = detail.find("window"); it != detail.end() && it->is_object()) {
        return *it;
    }
    if (const auto it = detail.find("windows");
        it != detail.end() && it->is_array() && !it->empty()) {
        return it->front();
    }
    return detail;
}

QString in_dir(const QString& dir, const QString& path) {
    return QFileInfo(path).isAbsolute() ? path : QDir(dir).filePath(path);
}

}  // namespace

json MacroRunner::StepResult::to_json() const {
    json out = {{"index", index},
                {"action", action.toStdString()},
                {"ok", ok()},
                {"ms", ms},
                {"attempts", attempts}};
    if (ok()) {
        out["detail"] = detail;
    } else {
        out["failure"] = Outcome::word(failure);
        out["error"] = error.toStdString();
        if (!detail.empty()) {
            out["detail"] = detail;
        }
    }
    if (!screenshot.isEmpty()) {
        out["screenshot"] = screenshot.toStdString();
    }
    return out;
}

bool MacroRunner::Result::ok() const {
    return failure() == Failure::None && skipped == 0;
}

Outcome::Failure MacroRunner::Result::failure() const {
    for (const auto& step : steps) {
        if (!step.ok()) {
            return step.failure;
        }
    }
    return Failure::None;
}

json MacroRunner::Result::to_json() const {
    json list = json::array();
    int failed = 0;
    for (const auto& step : steps) {
        list.push_back(step.to_json());
        failed += step.ok() ? 0 : 1;
    }
    json out = {{"ok", ok()},       {"ms", ms},           {"run", steps.size()},
                {"failed", failed}, {"skipped", skipped}, {"steps", std::move(list)}};
    if (!output_dir.isEmpty()) {
        out["output_dir"] = output_dir.toStdString();
    }
    return out;
}

std::optional<json> MacroRunner::substitute(const json& value, const std::string& key,
                                            QString* error) const {
    if (value.is_object()) {
        json out = json::object();
        for (const auto& [name, entry] : value.items()) {
            auto replaced = substitute(entry, name, error);
            if (!replaced) {
                return std::nullopt;
            }
            out[name] = std::move(*replaced);
        }
        return out;
    }
    if (value.is_array()) {
        json out = json::array();
        for (const auto& entry : value) {
            auto replaced = substitute(entry, key, error);
            if (!replaced) {
                return std::nullopt;
            }
            out.push_back(std::move(*replaced));
        }
        return out;
    }
    if (!value.is_string()) {
        return value;
    }
    const QString text = QString::fromStdString(value.get<std::string>());
    if (text.startsWith(QLatin1String("$$"))) {
        return json(text.mid(1).toStdString());
    }
    const QString name = ActionSpecs::capture_of(value);
    if (name.isEmpty()) {
        return value;
    }
    const auto captured = captures_.find(name);
    if (captured == captures_.end()) {
        *error = QStringLiteral("$%1 holds nothing: the step that captures it did not succeed")
                     .arg(name);
        return std::nullopt;
    }
    const QString field = text.section(QLatin1Char('.'), 1);
    const std::string wanted = !field.isEmpty()  ? field.toStdString()
                               : key == "window" ? std::string{"hwnd"}
                                                 : key;
    if (!captured->is_object()) {
        if (field.isEmpty()) {
            return *captured;
        }
    } else if (const auto it = captured->find(wanted); it != captured->end()) {
        return *it;
    }
    QStringList fields;
    if (captured->is_object()) {
        for (const auto& [entry, ignored] : captured->items()) {
            fields << QString::fromStdString(entry);
        }
    }
    *error = QStringLiteral("$%1 has no %2 (it has %3)")
                 .arg(name, QString::fromStdString(wanted),
                      fields.isEmpty() ? QStringLiteral("no fields")
                                       : fields.join(QStringLiteral(", ")));
    return std::nullopt;
}

MacroRunner::Result MacroRunner::run(const Macro& macro, const Progress& progress) {
    Result result;
    QElapsedTimer total;
    total.start();
    result.output_dir = macro.output_dir.isEmpty()
                            ? QDir(actions_.automation().files())
                                  .filePath(QStringLiteral("macros/%1")
                                                .arg(QDateTime::currentDateTime().toString(
                                                    QStringLiteral("yyyyMMdd-HHmmss-zzz"))))
                            : QFileInfo(macro.output_dir).absoluteFilePath();
    captures_.clear();
    LSW_INFO("automation: macro of {} steps, files in {}", macro.steps.size(),
             result.output_dir.toStdString());
    for (qsizetype i = 0; i < macro.steps.size(); ++i) {
        const Macro::Step& step = macro.steps[i];
        StepResult done;
        done.index = step.index;
        done.action = step.action;
        QElapsedTimer clock;
        clock.start();
        Outcome outcome;
        for (int attempt = 0; attempt <= step.retries; ++attempt) {
            done.attempts = attempt + 1;
            QString why;
            auto args = substitute(step.args, {}, &why);
            if (!args) {
                outcome = Outcome::fail(Failure::Invalid, why);
                break;
            }
            if (step.action == QLatin1String("screenshot") &&
                (!args->contains("save") || (*args)["save"].is_string())) {
                const QString save =
                    args->contains("save")
                        ? QString::fromStdString((*args)["save"].get<std::string>())
                        : QStringLiteral("step-%1-screenshot.png")
                              .arg(step.index, 2, 10, QLatin1Char('0'));
                (*args)["save"] = in_dir(result.output_dir, save).toStdString();
            }
            outcome = actions_.run(step.action, *args, step.timeout);
            if (outcome.ok() || outcome.failure == Failure::Invalid) {
                break;
            }
            if (attempt < step.retries) {
                LSW_DEBUG("automation: step {} {} failed ({}); again in {} ms", step.index,
                          step.action.toStdString(), outcome.error.toStdString(),
                          step.retry_delay.count());
                Automation::pause(step.retry_delay);
            }
        }
        done.failure = outcome.failure;
        done.error = outcome.error;
        done.detail = outcome.detail;
        if (outcome.ok() && outcome.detail.contains("file")) {
            done.screenshot = QString::fromStdString(outcome.detail["file"].get<std::string>());
        }
        if (!outcome.ok() && step.screenshot_on_error.value_or(macro.screenshot_on_error)) {
            const QString file = QDir(result.output_dir)
                                     .filePath(QStringLiteral("step-%1-error.png")
                                                   .arg(step.index, 2, 10, QLatin1Char('0')));
            const Outcome shot =
                actions_.run(QStringLiteral("screenshot"), {{"save", file.toStdString()}});
            if (shot.ok()) {
                done.screenshot = file;
            } else {
                done.detail["screenshot_error"] = shot.error.toStdString();
            }
        }
        if (outcome.ok() && !step.as.isEmpty()) {
            captures_.insert(step.as, capture_of(outcome.detail));
        }
        done.ms = clock.elapsed();
        if (progress) {
            progress(done);
        }
        result.steps.push_back(done);
        if (outcome.ok()) {
            Automation::pause(step.delay_after);
        } else if (step.stop_on_error.value_or(macro.stop_on_error)) {
            result.skipped = static_cast<int>(macro.steps.size() - i - 1);
            break;
        }
    }
    result.ms = total.elapsed();
    return result;
}

}  // namespace lsw::host::services::automation
