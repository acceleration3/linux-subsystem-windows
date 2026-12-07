#include "lsw/host/mcp/tools/automation_tool.hpp"

#include "lsw/host/mcp/tool_result.hpp"
#include "lsw/host/services/automation/action_specs.hpp"
#include "lsw/host/services/automation/actions.hpp"
#include "lsw/host/services/automation/macro.hpp"
#include "lsw/host/services/automation/macro_runner.hpp"
#include "lsw/host/services/automation/outcome.hpp"

#include <QFile>
#include <utility>

namespace lsw::host::mcp {

namespace {

using nlohmann::json;
using services::automation::Actions;
using services::automation::ActionSpecs;
using services::automation::Macro;
using services::automation::MacroRunner;
using services::automation::Outcome;

json failure_text(const QString& error, const char* failure, const json& detail = {}) {
    json body = {{"error", error.toStdString()}, {"failure", failure}};
    if (detail.is_object() && !detail.empty()) {
        body["detail"] = detail;
    }
    return ToolResult::text(body.dump(2), true);
}

json run_macro(Actions& actions, const json& args) {
    json document = args;
    if (const auto it = args.find("file"); it != args.end()) {
        if (!it->is_string()) {
            return failure_text(QStringLiteral("file is a path"), "invalid");
        }
        const QString path = QString::fromStdString(it->get<std::string>());
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly)) {
            return failure_text(
                QStringLiteral("could not read %1: %2").arg(path, file.errorString()), "invalid");
        }
        json loaded = json::parse(file.readAll().toStdString(), nullptr, false);
        if (loaded.is_discarded()) {
            return failure_text(QStringLiteral("%1 is not JSON").arg(path), "invalid");
        }
        document = loaded.is_array() ? json{{"steps", std::move(loaded)}} : std::move(loaded);
        for (const auto& [key, value] : args.items()) {
            if (key != "file" && document.is_object()) {
                document[key] = value;
            }
        }
    }
    QString why;
    const auto macro = Macro::parse(document, &why);
    if (!macro) {
        return failure_text(why, "invalid");
    }
    MacroRunner runner(actions);
    const MacroRunner::Result result = runner.run(*macro);
    return ToolResult::text(result.to_json().dump(2), !result.ok());
}

json macro_schema() {
    return {
        {"type", "object"},
        {"properties",
         {{"steps",
           {{"type", "array"},
            {"items", {{"type", "object"}}},
            {"description", "The steps, each {\"action\": <name>, its fields...}."}}},
          {"file",
           {{"type", "string"},
            {"description", "A macro file on the host to run instead of steps: a list of "
                            "steps or an object with steps."}}},
          {"stop_on_error",
           {{"type", "boolean"}, {"description", "Stop at the first failed step (true)."}}},
          {"screenshot_on_error",
           {{"type", "boolean"},
            {"description", "Capture the desktop when a step fails (false)."}}},
          {"output_dir",
           {{"type", "string"}, {"description", "Where screenshots go; a new folder by default."}}},
          {"comment", {{"type", "string"}}}}},
        {"additionalProperties", false}};
}

}  // namespace

AutomationTool::AutomationTool(std::string name, std::string description, json schema,
                               Handler handler)
    : name_(std::move(name)), description_(std::move(description)), schema_(std::move(schema)),
      handler_(std::move(handler)) {}

json AutomationTool::call(const json& args) {
    return handler_(args);
}

json AutomationTool::result_of(const Outcome& outcome) {
    if (!outcome.ok()) {
        return failure_text(outcome.error, Outcome::word(outcome.failure), outcome.detail);
    }
    const std::string text = outcome.detail.dump(2);
    if (!outcome.image) {
        return ToolResult::text(text);
    }
    return ToolResult::image(text, outcome.image->data.toBase64().toStdString(),
                             outcome.image->mime_type().toStdString());
}

std::vector<std::unique_ptr<AutomationTool>> AutomationTool::all(Actions& actions) {
    std::vector<std::unique_ptr<AutomationTool>> tools;
    for (const char* name : {"screenshot", "display_layout", "find_windows", "window_action",
                             "wait_window", "key_press", "type_text", "mouse"}) {
        const auto* spec = ActionSpecs::find(QString::fromLatin1(name));
        const QString action = spec->name;
        tools.push_back(std::make_unique<AutomationTool>(
            name, spec->summary.toStdString(), ActionSpecs::schema(*spec),
            [&actions, action](const json& args) { return result_of(actions.run(action, args)); }));
    }
    tools.push_back(std::make_unique<AutomationTool>(
        "run_macro",
        (QStringLiteral("Runs a macro of guest automation steps and answers with each "
                        "step's result. ") +
         Macro::reference())
            .toStdString(),
        macro_schema(), [&actions](const json& args) { return run_macro(actions, args); }));
    return tools;
}

}  // namespace lsw::host::mcp
