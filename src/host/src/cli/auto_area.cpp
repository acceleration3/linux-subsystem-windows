#include "lsw/host/cli/auto_area.hpp"

#include "lsw/host/cli/guest_access.hpp"
#include "lsw/host/services/automation/action_specs.hpp"
#include "lsw/host/services/automation/actions.hpp"
#include "lsw/host/services/automation/automation.hpp"
#include "lsw/host/services/automation/macro.hpp"
#include "lsw/host/services/automation/macro_runner.hpp"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QTextStream>
#include <algorithm>
#include <cstdio>
#include <nlohmann/json.hpp>
#include <optional>

namespace lsw::host::cli {

namespace {

namespace automation = services::automation;
using automation::ActionSpecs;
using automation::Outcome;
using Failure = Outcome::Failure;
using nlohmann::json;
using Tone = Output::Tone;

OptionSpec opt(const char* name, const char* value, const char* help) {
    return {QString::fromLatin1(name), QString::fromLatin1(value), QString::fromUtf8(help)};
}

ExitCode code_of(Failure failure) {
    switch (failure) {
    case Failure::None:
        return ExitCode::Done;
    case Failure::Invalid:
        return ExitCode::Usage;
    case Failure::Offline:
    case Failure::Unreachable:
    case Failure::TooOld:
    case Failure::NoBootScreen:
        return ExitCode::Offline;
    case Failure::NotFound:
        return ExitCode::NoMatch;
    case Failure::Timeout:
    case Failure::Refused:
        break;
    }
    return ExitCode::Failed;
}

QString text_of(const json& value) {
    return value.is_string() ? QString::fromStdString(value.get<std::string>()) : QString{};
}

int number_of(const json& object, const char* key) {
    const auto it = object.find(key);
    return it != object.end() && it->is_number() ? it->get<int>() : 0;
}

QString frame_of(const json& window) {
    return QStringLiteral("%1,%2 %3x%4")
        .arg(number_of(window, "x"))
        .arg(number_of(window, "y"))
        .arg(number_of(window, "width"))
        .arg(number_of(window, "height"));
}

QString file_name(const QString& path) {
    return path.section(QLatin1Char('\\'), -1).section(QLatin1Char('/'), -1);
}

QString window_label(const json& window) {
    return QStringLiteral("\"%1\" (0x%2)")
        .arg(text_of(window.value("title", json())),
             QString::number(window.value("hwnd", std::uint64_t{0}), 16));
}

class Session {
public:
    Session(const Invocation& invocation, Context& context)
        : inv_(invocation), ctx_(context), out_(context.out),
          automation_(context.guest.rpc(), context.guest.qmp(),
                      QDir(context.cache_dir).filePath(QStringLiteral("automation"))),
          actions_(automation_) {}

    ExitCode run();

private:
    ExitCode usage(const QString& why);
    ExitCode connect();
    ExitCode failed(const Outcome& outcome);
    // Validates, starts Windows when the action needs its agent, runs it.
    ExitCode act(const QString& action, const json& args, Outcome* outcome);

    // The option as an integer; usage_ says why not.
    std::optional<std::int64_t> integer(const char* name);
    bool put_integer(json& args, const char* option, const char* field);
    bool put_query(json& args);
    // --window, or the topmost window --title, --title-regex, --exe and --pid name.
    bool put_window(json& args);
    bool put_points(json& args, const QStringList& words);

    ExitCode screenshot();
    ExitCode layout();
    ExitCode windows();
    ExitCode window();
    ExitCode wait_window();
    ExitCode key();
    ExitCode type();
    ExitCode click();
    ExitCode mouse();
    ExitCode pointer(const QString& command, const QStringList& points);
    ExitCode run_macro();
    ExitCode actions();

    const Invocation& inv_;
    Context& ctx_;
    Output& out_;
    automation::Automation automation_;
    automation::Actions actions_;
    QString usage_;
};

ExitCode Session::run() {
    using Handler = ExitCode (Session::*)();
    static const QHash<QString, Handler> handlers{
        {QStringLiteral("screenshot"), &Session::screenshot},
        {QStringLiteral("layout"), &Session::layout},
        {QStringLiteral("windows"), &Session::windows},
        {QStringLiteral("window"), &Session::window},
        {QStringLiteral("wait-window"), &Session::wait_window},
        {QStringLiteral("key"), &Session::key},
        {QStringLiteral("type"), &Session::type},
        {QStringLiteral("click"), &Session::click},
        {QStringLiteral("mouse"), &Session::mouse},
        {QStringLiteral("run"), &Session::run_macro},
        {QStringLiteral("actions"), &Session::actions},
    };
    const auto handler = handlers.find(inv_.command);
    return handler == handlers.end() ? ExitCode::Usage : (this->*(*handler))();
}

ExitCode Session::usage(const QString& why) {
    out_.error(why);
    out_.document({{"error", why.toStdString()}, {"failure", "invalid"}});
    return ExitCode::Usage;
}

ExitCode Session::connect() {
    QString why;
    const ExitCode code = ctx_.guest.ensure(!inv_.no_start, out_, &why);
    if (code != ExitCode::Done) {
        out_.error(why, inv_.no_start ? QString{}
                                      : QStringLiteral("Without --no-start, the command starts "
                                                       "Windows."));
        out_.document({{"error", why.toStdString()}, {"failure", "offline"}});
    }
    return code;
}

ExitCode Session::failed(const Outcome& outcome) {
    out_.error(outcome.error);
    json body = {{"error", outcome.error.toStdString()},
                 {"failure", Outcome::word(outcome.failure)}};
    if (!outcome.detail.empty()) {
        body["detail"] = outcome.detail;
    }
    out_.document(body);
    return code_of(outcome.failure);
}

ExitCode Session::act(const QString& action, const json& args, Outcome* outcome) {
    if (const QString why = ActionSpecs::validate(action, args); !why.isEmpty()) {
        return usage(why);
    }
    if (ActionSpecs::needs_agent(action, args)) {
        if (const ExitCode code = connect(); code != ExitCode::Done) {
            return code;
        }
    } else if (action == QLatin1String("type_text")) {
        // Typing goes through the agent when it answers, and asking it finds it.
        (void)ctx_.guest.answers_now();
    }
    *outcome = actions_.run(action, args);
    return outcome->ok() ? ExitCode::Done : failed(*outcome);
}

std::optional<std::int64_t> Session::integer(const char* name) {
    const QString text = inv_.value(QString::fromLatin1(name));
    if (text.isEmpty()) {
        return std::nullopt;
    }
    bool ok = false;
    const qlonglong value = text.toLongLong(&ok, 0);
    if (!ok) {
        usage_ = QStringLiteral("--%1 takes a number, not %2").arg(QLatin1String(name), text);
        return std::nullopt;
    }
    return value;
}

bool Session::put_integer(json& args, const char* option, const char* field) {
    if (const auto value = integer(option)) {
        args[field] = *value;
    }
    return usage_.isEmpty();
}

bool Session::put_query(json& args) {
    for (const auto& [option, field] :
         {std::pair{"title", "title"}, {"title-regex", "title_regex"}, {"exe", "exe"}}) {
        if (const QString value = inv_.value(QString::fromLatin1(option)); !value.isEmpty()) {
            args[field] = value.toStdString();
        }
    }
    return put_integer(args, "pid", "pid");
}

bool Session::put_window(json& args) {
    if (const auto hwnd = integer("window")) {
        args["window"] = *hwnd;
        return true;
    }
    json query = json::object();
    if (!usage_.isEmpty() || !put_query(query)) {
        return false;
    }
    if (!query.empty()) {
        args["window"] = std::move(query);
    }
    return true;
}

bool Session::put_points(json& args, const QStringList& words) {
    if (words.size() != 0 && words.size() != 2 && words.size() != 4) {
        usage_ = QStringLiteral("give x y, and for drag also to-x to-y");
        return false;
    }
    static const char* const names[] = {"x", "y", "to_x", "to_y"};
    for (qsizetype i = 0; i < words.size(); ++i) {
        bool ok = false;
        const int value = words[i].toInt(&ok);
        if (!ok) {
            usage_ = QStringLiteral("%1 is not a coordinate").arg(words[i]);
            return false;
        }
        args[names[i]] = value;
    }
    return true;
}

ExitCode Session::screenshot() {
    json args = json::object();
    if (inv_.flag(QStringLiteral("boot"))) {
        args["source"] = "boot";
    }
    if (!put_window(args) || !put_integer(args, "max-width", "max_width") ||
        !put_integer(args, "max-height", "max_height") ||
        !put_integer(args, "quality", "quality")) {
        return usage(usage_);
    }
    if (const QString rect = inv_.value(QStringLiteral("rect")); !rect.isEmpty()) {
        const QStringList parts = rect.split(QLatin1Char(','));
        QVector<int> numbers;
        for (const auto& part : parts) {
            bool ok = false;
            numbers << part.trimmed().toInt(&ok);
            if (!ok) {
                numbers.clear();
                break;
            }
        }
        if (numbers.size() != 4) {
            return usage(QStringLiteral("--rect is x,y,width,height, not %1").arg(rect));
        }
        args["rect"] = {
            {"x", numbers[0]}, {"y", numbers[1]}, {"width", numbers[2]}, {"height", numbers[3]}};
    }
    const QString format = inv_.value(QStringLiteral("format"));
    if (!format.isEmpty()) {
        args["format"] = format.toStdString();
    }
    for (const char* flag : {"cursor", "occluded"}) {
        if (inv_.flag(QString::fromLatin1(flag))) {
            args[flag] = true;
        }
    }
    QString file = inv_.value(QStringLiteral("out"));
    const bool to_stdout = file == QLatin1String("-");
    if (!to_stdout) {
        if (file.isEmpty()) {
            file =
                QStringLiteral("lsw-screenshot-%1.%2")
                    .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd-HHmmss")),
                         format == QLatin1String("jpeg") ? QStringLiteral("jpg")
                                                         : QStringLiteral("png"));
        }
        args["save"] = QFileInfo(file).absoluteFilePath().toStdString();
    }
    Outcome shot;
    if (const ExitCode code = act(QStringLiteral("screenshot"), args, &shot);
        code != ExitCode::Done) {
        return code;
    }
    if (to_stdout) {
        out_.binary(shot.image->data);
        return ExitCode::Done;
    }
    out_.document(shot.detail);
    out_.line(QStringLiteral("Wrote %1: %2x%3 of %4 %5")
                  .arg(text_of(shot.detail["file"]))
                  .arg(shot.image->width)
                  .arg(shot.image->height)
                  .arg(args.contains("source") ? QStringLiteral("the boot screen at")
                                               : QStringLiteral("the desktop at"))
                  .arg(QStringLiteral("%1,%2 %3x%4")
                           .arg(shot.image->source.x())
                           .arg(shot.image->source.y())
                           .arg(shot.image->source.width())
                           .arg(shot.image->source.height())));
    return ExitCode::Done;
}

ExitCode Session::layout() {
    Outcome got;
    if (const ExitCode code = act(QStringLiteral("display_layout"), json::object(), &got);
        code != ExitCode::Done) {
        return code;
    }
    const json& body = got.detail;
    out_.document(body);
    out_.line(QStringLiteral("Desktop %1, input goes to the %2 desktop")
                  .arg(frame_of(body.value("virtual", json::object())),
                       text_of(body.value("input_desktop", json("?")))));
    QVector<QStringList> rows;
    for (const auto& screen : body.value("screens", json::array())) {
        rows.push_back({text_of(screen.value("name", json())),
                        screen.value("primary", false) ? QStringLiteral("primary") : QString{},
                        frame_of(screen),
                        QStringLiteral("%1%").arg(number_of(screen, "scale_percent")),
                        text_of(screen.value("adapter", json()))});
    }
    out_.table({QStringLiteral("MONITOR"), QString{}, QStringLiteral("FRAME"),
                QStringLiteral("SCALE"), QStringLiteral("ADAPTER")},
               rows);
    if (const auto cursor = body.find("cursor"); cursor != body.end() && cursor->is_object()) {
        out_.line(QStringLiteral("Pointer at %1,%2")
                      .arg(number_of(*cursor, "x"))
                      .arg(number_of(*cursor, "y")));
    }
    return ExitCode::Done;
}

ExitCode Session::windows() {
    json args = json::object();
    if (!put_query(args)) {
        return usage(usage_);
    }
    Outcome found;
    if (const ExitCode code = act(QStringLiteral("find_windows"), args, &found);
        code != ExitCode::Done) {
        return code;
    }
    out_.document(found.detail);
    QVector<QStringList> rows;
    for (const auto& window : found.detail.value("windows", json::array())) {
        QStringList state;
        for (const char* flag : {"foreground", "minimized", "maximized"}) {
            if (window.value(flag, false)) {
                state << QString::fromLatin1(flag);
            }
        }
        rows.push_back({QStringLiteral("0x%1").arg(
                            QString::number(window.value("hwnd", std::uint64_t{0}), 16)),
                        QString::number(window.value("pid", 0)), frame_of(window),
                        state.join(QLatin1Char(',')), text_of(window.value("title", json())),
                        file_name(text_of(window.value("exe_path", json())))});
    }
    out_.table({QStringLiteral("HWND"), QStringLiteral("PID"), QStringLiteral("FRAME"),
                QStringLiteral("STATE"), QStringLiteral("TITLE"), QStringLiteral("EXE")},
               rows, QStringLiteral("%1 windows").arg(rows.size()));
    return ExitCode::Done;
}

ExitCode Session::window() {
    json args = {{"command", inv_.args.value(0).toStdString()}};
    if (!put_window(args) || !put_integer(args, "x", "x") || !put_integer(args, "y", "y") ||
        !put_integer(args, "width", "width") || !put_integer(args, "height", "height")) {
        return usage(usage_);
    }
    if (!args.contains("window")) {
        return usage(QStringLiteral("say which window: --window, --title, --title-regex, --exe "
                                    "or --pid"));
    }
    Outcome done;
    if (const ExitCode code = act(QStringLiteral("window_action"), args, &done);
        code != ExitCode::Done) {
        return code;
    }
    out_.document(done.detail);
    QString line =
        QStringLiteral("%1: %2").arg(inv_.args.value(0), window_label(done.detail["window"]));
    if (done.detail.contains("width")) {
        line += QStringLiteral(", now %1").arg(frame_of(done.detail));
    }
    out_.line(line, Tone::Ok);
    return ExitCode::Done;
}

ExitCode Session::wait_window() {
    json args = json::object();
    if (!put_query(args) || !put_integer(args, "timeout", "timeout_ms")) {
        return usage(usage_);
    }
    if (const auto hwnd = integer("window")) {
        args["window"] = *hwnd;
    } else if (!usage_.isEmpty()) {
        return usage(usage_);
    }
    if (const QString until = inv_.value(QStringLiteral("until")); !until.isEmpty()) {
        args["until"] = QString(until).replace(QLatin1Char('-'), QLatin1Char('_')).toStdString();
    }
    Outcome done;
    if (const ExitCode code = act(QStringLiteral("wait_window"), args, &done);
        code != ExitCode::Done) {
        return code;
    }
    out_.document(done.detail);
    const auto waited = done.detail.value("waited_ms", 0);
    if (done.detail.contains("from")) {
        out_.line(QStringLiteral("%1 was \"%2\", after %3 ms")
                      .arg(window_label(done.detail["window"]), text_of(done.detail["from"]))
                      .arg(waited));
    } else if (done.detail.contains("window")) {
        out_.line(
            QStringLiteral("%1 after %2 ms").arg(window_label(done.detail["window"])).arg(waited));
    } else {
        out_.line(QStringLiteral("gone after %1 ms").arg(waited));
    }
    return ExitCode::Done;
}

ExitCode Session::key() {
    json keys = json::array();
    for (const auto& word : inv_.args) {
        keys.push_back(word.toStdString());
    }
    json args = {{"keys", std::move(keys)}};
    if (!put_integer(args, "hold", "hold_ms") || !put_integer(args, "delay", "delay_ms") ||
        !put_integer(args, "repeat", "repeat")) {
        return usage(usage_);
    }
    Outcome done;
    if (const ExitCode code = act(QStringLiteral("key_press"), args, &done);
        code != ExitCode::Done) {
        return code;
    }
    out_.document(done.detail);
    QStringList pressed;
    for (const auto& chord : done.detail.value("keys", json::array())) {
        pressed << text_of(chord);
    }
    out_.line(QStringLiteral("Pressed %1").arg(pressed.join(QLatin1Char(' '))));
    return ExitCode::Done;
}

ExitCode Session::type() {
    QString text = inv_.args.join(QLatin1Char(' '));
    if (inv_.args.isEmpty() || inv_.args == QStringList{QStringLiteral("-")}) {
        QTextStream in(stdin);
        text = in.readAll();
    }
    json args = {{"text", text.toStdString()}};
    if (const QString via = inv_.value(QStringLiteral("via")); !via.isEmpty()) {
        args["via"] = via.toStdString();
    }
    if (!put_integer(args, "char-delay", "char_delay_ms")) {
        return usage(usage_);
    }
    Outcome done;
    if (const ExitCode code = act(QStringLiteral("type_text"), args, &done);
        code != ExitCode::Done) {
        return code;
    }
    out_.document(done.detail);
    const bool agent = text_of(done.detail.value("via", json())) == QLatin1String("agent");
    out_.line(
        QStringLiteral("Typed %1 characters %2")
            .arg(done.detail.value("sent", 0))
            .arg(agent ? QStringLiteral("through the agent") : QStringLiteral("with key presses")));
    if (done.detail.contains("fallback")) {
        out_.note(text_of(done.detail["fallback"]));
    }
    if (done.detail.contains("warning")) {
        out_.note(text_of(done.detail["warning"]));
    }
    return ExitCode::Done;
}

ExitCode Session::click() {
    return pointer(QStringLiteral("click"), inv_.args);
}

ExitCode Session::mouse() {
    return pointer(inv_.args.value(0), inv_.args.mid(1));
}

ExitCode Session::pointer(const QString& command, const QStringList& points) {
    json args = {{"command", command.toStdString()}};
    if (!put_points(args, points) || !put_window(args) || !put_integer(args, "count", "count") ||
        !put_integer(args, "amount", "amount") || !put_integer(args, "steps", "steps") ||
        !put_integer(args, "hold", "hold_ms")) {
        return usage(usage_);
    }
    for (const auto& [option, field] : {std::pair{"button", "button"},
                                        {"direction", "direction"},
                                        {"modifiers", "modifiers"},
                                        {"coordinates", "coordinates"}}) {
        if (const QString value = inv_.value(QString::fromLatin1(option)); !value.isEmpty()) {
            args[field] = value.toStdString();
        }
    }
    if (args.contains("window") && !args.contains("coordinates")) {
        args["coordinates"] = "window";
    }
    Outcome done;
    if (const ExitCode code = act(QStringLiteral("mouse"), args, &done); code != ExitCode::Done) {
        return code;
    }
    out_.document(done.detail);
    QString line = command;
    if (args.contains("x")) {
        line += QStringLiteral(" at %1,%2")
                    .arg(args.value("to_x", args["x"].get<int>()))
                    .arg(args.value("to_y", args["y"].get<int>()));
    }
    if (const auto cursor = done.detail.find("cursor"); cursor != done.detail.end()) {
        line += QStringLiteral("; the pointer is at %1,%2")
                    .arg(number_of(*cursor, "x"))
                    .arg(number_of(*cursor, "y"));
    }
    out_.line(line);
    if (done.detail.contains("warning")) {
        out_.note(text_of(done.detail["warning"]));
    }
    return ExitCode::Done;
}

ExitCode Session::run_macro() {
    const QString path = inv_.args.value(0);
    QByteArray bytes;
    if (path == QLatin1String("-")) {
        QFile in;
        if (in.open(stdin, QIODevice::ReadOnly)) {
            bytes = in.readAll();
        }
    } else {
        QFile in(path);
        if (!in.open(QIODevice::ReadOnly)) {
            return usage(QStringLiteral("could not read %1: %2").arg(path, in.errorString()));
        }
        bytes = in.readAll();
    }
    json document = json::parse(bytes.toStdString(), nullptr, false);
    if (document.is_discarded()) {
        return usage(QStringLiteral("%1 is not JSON")
                         .arg(path == QLatin1String("-") ? QStringLiteral("stdin") : path));
    }
    if (document.is_array()) {
        document = json{{"steps", std::move(document)}};
    }
    if (document.is_object()) {
        if (inv_.flag(QStringLiteral("continue"))) {
            document["stop_on_error"] = false;
        }
        if (inv_.flag(QStringLiteral("screenshot-on-error"))) {
            document["screenshot_on_error"] = true;
        }
        if (const QString dir = inv_.value(QStringLiteral("output-dir")); !dir.isEmpty()) {
            document["output_dir"] = QFileInfo(dir).absoluteFilePath().toStdString();
        }
    }
    QString why;
    const auto macro = automation::Macro::parse(document, &why);
    if (!macro) {
        return usage(why);
    }
    const bool agent = std::any_of(macro->steps.begin(), macro->steps.end(), [](const auto& step) {
        return ActionSpecs::needs_agent(step.action, step.args);
    });
    if (agent) {
        if (const ExitCode code = connect(); code != ExitCode::Done) {
            return code;
        }
    } else {
        (void)ctx_.guest.answers_now();
    }
    automation::MacroRunner runner(actions_);
    const auto result = runner.run(*macro, [this](const automation::MacroRunner::StepResult& step) {
        QString line = QStringLiteral("%1 %2 %3  %4 ms")
                           .arg(step.ok() ? QStringLiteral("ok  ") : QStringLiteral("FAIL"))
                           .arg(step.index)
                           .arg(step.action)
                           .arg(step.ms);
        if (step.attempts > 1) {
            line += QStringLiteral(", %1 attempts").arg(step.attempts);
        }
        if (!step.ok()) {
            line += QStringLiteral(": ") + step.error;
        }
        if (!step.screenshot.isEmpty()) {
            line += QStringLiteral("  [%1]").arg(step.screenshot);
        }
        out_.line(line, step.ok() ? Tone::Plain : Tone::Bad);
    });
    out_.document(result.to_json());
    int failed = 0;
    for (const auto& step : result.steps) {
        failed += step.ok() ? 0 : 1;
    }
    out_.line(QStringLiteral("%1 of %2 steps ran, %3 failed, %4 skipped, in %5 ms")
                  .arg(result.steps.size())
                  .arg(macro->steps.size())
                  .arg(failed)
                  .arg(result.skipped)
                  .arg(result.ms),
              result.ok() ? Tone::Ok : Tone::Bad);
    return result.ok() ? ExitCode::Done : code_of(result.failure());
}

ExitCode Session::actions() {
    json specs = json::object();
    for (const auto& spec : ActionSpecs::all()) {
        specs[spec.name.toStdString()] = {{"summary", spec.summary.toStdString()},
                                          {"schema", ActionSpecs::schema(spec)}};
    }
    out_.document({{"actions", std::move(specs)}, {"step_fields", [] {
                                                       json fields = json::array();
                                                       for (const auto& name :
                                                            automation::Macro::step_fields()) {
                                                           fields.push_back(name.toStdString());
                                                       }
                                                       return fields;
                                                   }()}});
    if (!out_.json()) {
        out_.raw(automation::Macro::reference());
    }
    return ExitCode::Done;
}

}  // namespace

QString AutoArea::name() const {
    return QStringLiteral("auto");
}

QString AutoArea::summary() const {
    return QStringLiteral("Guest automation: screenshots, windows, keys, typing, the mouse, "
                          "macros");
}

QVector<CommandSpec> AutoArea::commands() const {
    const QVector<OptionSpec> window = {
        opt("window", "HWND", "The window with this handle (0x1a2b or decimal)."),
        opt("title", "T", "The topmost window whose title contains T, in any case."),
        opt("title-regex", "R", "The topmost window whose title matches the expression R."),
        opt("exe", "E",
            "The topmost window of executable E (notepad, notepad.exe, or part of "
            "its path)."),
        opt("pid", "P", "The topmost window of process P or of a process it launched."),
    };
    const OptionSpec coordinates =
        opt("coordinates", "desktop|window|client|boot|tablet",
            "What x and y count from: the desktop (default), the window's frame or client area "
            "(default with a window option), the boot screen, or QEMU's 0..32767 tablet axes.");
    const OptionSpec modifiers = opt("modifiers", "KEYS", "Keys held meanwhile: ctrl, shift+alt…");
    QVector<OptionSpec> shot = {
        opt("out", "FILE", "Write it here, - for stdout (lsw-screenshot-<time>.png)."),
        opt("boot", "", "The boot screen, through QEMU: works before Windows runs."),
        opt("rect", "X,Y,W,H", "Only this region (of the window, with a window option)."),
        opt("max-width", "N", "Scale down to N pixels wide at most."),
        opt("max-height", "N", "Scale down to N pixels high at most."),
        opt("format", "png|jpeg", "The image format (png)."),
        opt("quality", "Q", "JPEG quality, 1 to 100."),
        opt("cursor", "", "Draw the pointer."),
        opt("occluded", "", "With a window: draw it even where others cover it."),
    };
    shot += window;
    QVector<OptionSpec> query = window.mid(1);
    QVector<OptionSpec> moving = window;
    moving +=
        {opt("x", "N", "move: the new left edge."), opt("y", "N", "move: the new top edge."),
         opt("width", "N", "move: the new width."), opt("height", "N", "move: the new height.")};
    QVector<OptionSpec> waiting = window;
    waiting += {opt("until", "appears|disappears|title-changes", "What to wait for (appears)."),
                opt("timeout", "MS", "How long at most (10000).")};
    QVector<OptionSpec> clicking = {
        opt("button", "left|right|middle|side|extra", "The button (left)."),
        opt("count", "N", "2 for a double click, 3 for a triple click."),
        opt("hold", "MS", "How long the button stays down (40)."), coordinates, modifiers};
    clicking += window;
    QVector<OptionSpec> pointing = clicking;
    pointing += {opt("direction", "up|down|left|right", "scroll: which way (down)."),
                 opt("amount", "N", "scroll: wheel notches (1)."),
                 opt("steps", "N", "drag: moves between its ends (10).")};
    return {
        {QStringLiteral("screenshot"),
         {},
         QStringLiteral("Captures the desktop, a window or a region through the agent, or the "
                        "boot screen through QEMU, into a file."),
         shot,
         0,
         0},
        {QStringLiteral("layout"),
         {},
         QStringLiteral("Windows' monitors in desktop pixels, the pointer, and the desktop that "
                        "takes input."),
         {},
         0,
         0},
        {QStringLiteral("windows"),
         {},
         QStringLiteral("The visible windows, topmost first; with conditions only those that "
                        "match (exit code 3 when none does)."),
         query,
         0,
         0},
        {QStringLiteral("window"), QStringLiteral("<focus|move|minimize|maximize|restore|close>"),
         QStringLiteral("Acts on one window."), moving, 1, 1},
        {QStringLiteral("wait-window"),
         {},
         QStringLiteral("Waits for a window to appear, to disappear, or for its title to "
                        "change."),
         waiting,
         0,
         0},
        {QStringLiteral("key"),
         QStringLiteral("<keys>..."),
         QStringLiteral("Presses keys through the VM's keyboard, wherever the guest is: "
                        "ctrl+shift+esc, win+r, alt+f4, ctrl+alt+delete, enter; several are "
                        "pressed one after the other. lsw-manager auto actions lists the names."),
         {opt("hold", "MS", "How long each chord is held (40)."),
          opt("delay", "MS", "The pause after each chord (40)."),
          opt("repeat", "N", "Press them all this many times.")},
         1,
         -1},
        {QStringLiteral("type"),
         QStringLiteral("[<text>...|-]"),
         QStringLiteral("Types text through the agent, or with key presses where the agent "
                        "cannot (a US layout's characters); without text or with -, reads "
                        "stdin."),
         {opt("via", "auto|agent|keys", "How to type it (auto)."),
          opt("char-delay", "MS", "The pause after each character.")},
         0,
         -1},
        {QStringLiteral("click"), QStringLiteral("[<x> <y>]"),
         QStringLiteral("Clicks at x, y, or where the pointer is. Coordinates below 0 (a "
                        "monitor left of or above the main one) go after --."),
         clicking, 0, 2},
        {QStringLiteral("mouse"),
         QStringLiteral("<move|click|down|up|drag|scroll> [<x> <y> [<to-x> <to-y>]]"),
         QStringLiteral("Moves, clicks, presses or releases a button, drags from x, y to to-x, "
                        "to-y, or scrolls, through the VM's tablet. Coordinates below 0 go "
                        "after --."),
         pointing, 1, 5},
        {QStringLiteral("run"),
         QStringLiteral("<file|->"),
         QStringLiteral("Runs a macro: a JSON list of steps or {\"steps\": [...]}, checked "
                        "whole before it starts. lsw-manager auto actions describes them."),
         {opt("output-dir", "DIR",
              "Where its screenshots go (a new folder under "
              "~/.cache/lsw/automation/macros)."),
          opt("continue", "", "Go on after a failed step."),
          opt("screenshot-on-error", "", "Capture the desktop when a step fails.")},
         1,
         1},
        {QStringLiteral("actions"),
         {},
         QStringLiteral("How to write a macro, and every action with its fields (--json: their "
                        "schemas)."),
         {},
         0,
         0},
    };
}

ExitCode AutoArea::run(const Invocation& invocation, Context& context) {
    Session session(invocation, context);
    return session.run();
}

}  // namespace lsw::host::cli
