#include "lsw/host/services/automation/actions.hpp"

#include "lsw/host/services/automation/action_specs.hpp"
#include "lsw/host/services/automation/boot_capture.hpp"
#include "lsw/host/services/automation/key_names.hpp"
#include "lsw/host/services/automation/tablet_mapping.hpp"
#include "lsw/host/services/automation/window_query.hpp"
#include "lsw/linkproto/commands.hpp"
#include "lsw/linkproto/features.hpp"

#include <QBuffer>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QImage>
#include <QSaveFile>
#include <algorithm>
#include <nlohmann/json.hpp>

namespace lsw::host::services::automation {

namespace {

using Failure = Outcome::Failure;
using nlohmann::json;
using namespace std::chrono_literals;

// The query the conditions of wait_window and assert_window make, with window narrowing it to
// one window.
json query_of(const json& args) {
    json query = json::object();
    for (const auto& key : WindowQuery::keys()) {
        if (const auto it = args.find(key.toStdString()); it != args.end()) {
            query[key.toStdString()] = *it;
        }
    }
    if (const auto it = args.find("window"); it != args.end()) {
        if (it->is_number()) {
            query["hwnd"] = it->get<std::uint64_t>();
        } else if (it->is_object()) {
            for (const auto& [key, value] : it->items()) {
                query[key] = value;
            }
        }
    }
    return query;
}

Outcome save(const Screenshot& shot, const QString& path, json* detail) {
    const QString file = QFileInfo(path).absoluteFilePath();
    (void)QDir().mkpath(QFileInfo(file).absolutePath());
    QSaveFile out(file);
    if (!out.open(QIODevice::WriteOnly) || out.write(shot.data) != shot.data.size() ||
        !out.commit()) {
        return Outcome::fail(Failure::Refused,
                             QStringLiteral("could not write %1: %2").arg(file, out.errorString()));
    }
    (*detail)["file"] = file.toStdString();
    return Outcome::done();
}

QString window_word(const GuestWindow& window) {
    return window.label();
}

}  // namespace

Outcome Actions::run(const QString& action, const json& args, Timeout timeout) {
    if (const QString why = ActionSpecs::validate(action, args); !why.isEmpty()) {
        return Outcome::fail(Failure::Invalid, why);
    }
    const ActionArgs in(args);
    if (action == QLatin1String("screenshot")) {
        return in.text("source") == QLatin1String("boot") ? boot_screenshot(in)
                                                          : screenshot(in, timeout);
    }
    if (action == QLatin1String("display_layout")) {
        return display_layout(timeout);
    }
    if (action == QLatin1String("find_windows")) {
        return find_windows(args);
    }
    if (action == QLatin1String("window_action")) {
        return window_action(in, timeout);
    }
    if (action == QLatin1String("wait_window")) {
        return wait_window(args, timeout);
    }
    if (action == QLatin1String("assert_window")) {
        return assert_window(args);
    }
    if (action == QLatin1String("key_press")) {
        return key_press(in);
    }
    if (action == QLatin1String("type_text")) {
        return type_text(in, timeout);
    }
    if (action == QLatin1String("mouse")) {
        return pointer_.act(args);
    }
    if (action == QLatin1String("launch")) {
        return launch(in, timeout);
    }
    if (action == QLatin1String("wait")) {
        Automation::pause(in.ms("ms", 0ms));
        return Outcome::done({{"ms", in.integer("ms", 0)}});
    }
    if (action == QLatin1String("clipboard_get")) {
        Outcome got = automation_.call(linkproto::cmd::kClipboardGet, json::object(),
                                       timeout.value_or(Automation::kCallTimeout));
        if (!got.ok()) {
            return got;
        }
        json detail = {{"text", got.detail.value("text", std::string{})},
                       {"has_image", got.detail.contains("png") || got.detail.contains("dib")}};
        return Outcome::done(std::move(detail));
    }
    if (action == QLatin1String("clipboard_set")) {
        return automation_.call(linkproto::cmd::kClipboardSet,
                                {{"text", in.text("text").toStdString()}},
                                timeout.value_or(Automation::kCallTimeout));
    }
    return uia(action, in, timeout);
}

Outcome Actions::hwnd_of(const json& window, std::uint64_t* hwnd) {
    if (window.is_number()) {
        *hwnd = window.get<std::uint64_t>();
        return Outcome::done();
    }
    GuestWindow found;
    Outcome resolved = automation_.resolve(window, &found);
    if (resolved.ok()) {
        *hwnd = found.hwnd;
    }
    return resolved;
}

Outcome Actions::screenshot(const ActionArgs& args, Timeout timeout) {
    if (Outcome needed = automation_.need(linkproto::feature::kScreenshot,
                                          QStringLiteral("screenshots of the desktop"));
        !needed.ok()) {
        return needed;
    }
    json params = json::object();
    if (args.has("window")) {
        std::uint64_t hwnd = 0;
        if (Outcome found = hwnd_of(args.raw("window"), &hwnd); !found.ok()) {
            return found;
        }
        params["window"] = hwnd;
    }
    for (const char* key :
         {"rect", "occluded", "cursor", "max_width", "max_height", "format", "quality"}) {
        if (args.has(key)) {
            params[key] = args.raw(key);
        }
    }
    Outcome got = automation_.call(linkproto::cmd::kScreenshot, params,
                                   timeout.value_or(std::chrono::milliseconds(20s)));
    if (!got.ok()) {
        return got;
    }
    const json& body = got.detail;
    Screenshot shot;
    shot.data =
        QByteArray::fromBase64(QByteArray::fromStdString(body.value("data", std::string{})));
    if (shot.data.isEmpty()) {
        return Outcome::fail(Failure::Refused,
                             QStringLiteral("the agent's screenshot holds no image"));
    }
    shot.format = QString::fromStdString(body.value("format", std::string{"png"}));
    shot.width = body.value("width", 0);
    shot.height = body.value("height", 0);
    shot.source = QRect(body.value("x", 0), body.value("y", 0), body.value("source_width", 0),
                        body.value("source_height", 0));
    json detail = shot.to_json();
    if (args.has("save")) {
        if (Outcome saved = save(shot, args.text("save"), &detail); !saved.ok()) {
            return saved;
        }
    }
    Outcome done = Outcome::done(std::move(detail));
    done.image = std::move(shot);
    return done;
}

Outcome Actions::boot_screenshot(const ActionArgs& args) {
    QImage image;
    if (Outcome shot = BootCapture(automation_.qmp()).capture(&image); !shot.ok()) {
        return shot;
    }
    QRect source = image.rect();
    if (const auto rect = args.rect("rect")) {
        source = rect->intersected(image.rect());
        if (source.isEmpty()) {
            return Outcome::fail(Failure::Invalid,
                                 QStringLiteral("the region is outside the boot screen (%1x%2)")
                                     .arg(image.width())
                                     .arg(image.height()));
        }
        image = image.copy(source);
    }
    const int max_width = static_cast<int>(args.integer("max_width", image.width()));
    const int max_height = static_cast<int>(args.integer("max_height", image.height()));
    if (image.width() > max_width || image.height() > max_height) {
        image = image.scaled(max_width, max_height, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    Screenshot shot;
    shot.format = args.text("format", QStringLiteral("png"));
    shot.width = image.width();
    shot.height = image.height();
    shot.source = source;
    QBuffer buffer(&shot.data);
    buffer.open(QIODevice::WriteOnly);
    const QByteArray qt_format = shot.format == QLatin1String("jpeg") ? "JPEG" : "PNG";
    if (!image.save(&buffer, qt_format.constData(),
                    static_cast<int>(args.integer("quality", -1)))) {
        return Outcome::fail(Failure::Refused,
                             QStringLiteral("this computer's Qt cannot write %1").arg(shot.format));
    }
    json detail = shot.to_json();
    detail["source"] = "boot";
    if (args.has("save")) {
        if (Outcome saved = save(shot, args.text("save"), &detail); !saved.ok()) {
            return saved;
        }
    }
    Outcome done = Outcome::done(std::move(detail));
    done.image = std::move(shot);
    return done;
}

Outcome Actions::display_layout(Timeout timeout) {
    if (Outcome needed =
            automation_.need(linkproto::feature::kDisplayLayout, QStringLiteral("display_layout"));
        !needed.ok()) {
        return needed;
    }
    Outcome got = automation_.call(linkproto::cmd::kDisplayLayout, json::object(),
                                   timeout.value_or(Automation::kCallTimeout));
    if (!got.ok()) {
        return got;
    }
    if (const auto layout = DisplayLayout::from_json(got.detail)) {
        const QRect span = TabletMapping::over_desktop(*layout).span();
        got.detail["tablet"] = {
            {"x", span.x()}, {"y", span.y()}, {"width", span.width()}, {"height", span.height()}};
    }
    return got;
}

Outcome Actions::find_windows(const json& args) {
    QString why;
    const auto query = WindowQuery::from_json(args, &why);
    if (!query) {
        return Outcome::fail(Failure::Invalid, why);
    }
    QVector<GuestWindow> all;
    if (Outcome listed = automation_.windows(&all); !listed.ok()) {
        return listed;
    }
    json windows = json::array();
    for (const auto& window : all) {
        if (query->matches(window)) {
            windows.push_back(window.to_json());
        }
    }
    const auto count = windows.size();
    json detail = {{"windows", std::move(windows)}, {"count", count}};
    if (count == 0 && !query->empty()) {
        Outcome none = Outcome::fail(
            Failure::NotFound, QStringLiteral("no window matches: %1").arg(query->describe()));
        none.detail = std::move(detail);
        return none;
    }
    return Outcome::done(std::move(detail));
}

Outcome Actions::window_action(const ActionArgs& args, Timeout timeout) {
    GuestWindow window;
    if (Outcome found = automation_.resolve(args.raw("window"), &window); !found.ok()) {
        return found;
    }
    const QString command = args.text("command");
    const auto limit = timeout.value_or(Automation::kCallTimeout);
    Outcome done;
    if (command == QLatin1String("close")) {
        done = automation_.call(linkproto::cmd::kCloseWindow, {{"hwnd", window.hwnd}}, limit);
        if (done.failure == Failure::Refused) {
            done.error =
                QStringLiteral("%1 did not take the request to close").arg(window_word(window));
        }
    } else {
        const char* feature = command == QLatin1String("focus")  ? linkproto::feature::kWindowFocus
                              : command == QLatin1String("move") ? linkproto::feature::kWindowMove
                                                                 : nullptr;
        if (feature != nullptr) {
            if (Outcome needed =
                    automation_.need(feature, QStringLiteral("window_action %1").arg(command));
                !needed.ok()) {
                return needed;
            }
        }
        json params = {{"hwnd", window.hwnd}, {"command", command.toStdString()}};
        for (const char* key : {"x", "y", "width", "height"}) {
            if (args.has(key)) {
                params[key] = args.integer(key, 0);
            }
        }
        done = automation_.call(linkproto::cmd::kWindowCommand, params, limit);
    }
    if (!done.ok()) {
        return done;
    }
    done.detail["command"] = command.toStdString();
    done.detail["window"] = window.to_json();
    return done;
}

Outcome Actions::wait_window(const json& args, Timeout timeout) {
    const ActionArgs in(args);
    const QString until = in.text("until", QStringLiteral("appears"));
    const auto limit = in.ms("timeout_ms", timeout.value_or(kWaitWindow));
    QString why;
    const auto query = WindowQuery::from_json(query_of(args), &why);
    if (!query) {
        return Outcome::fail(Failure::Invalid, why);
    }
    QElapsedTimer clock;
    clock.start();
    std::optional<GuestWindow> watched;
    for (;;) {
        QVector<GuestWindow> all;
        const Outcome listed = automation_.windows(&all);
        // A restarting agent or a slow answer is not the end of a wait.
        if (!listed.ok() && listed.failure != Failure::Unreachable &&
            listed.failure != Failure::Timeout) {
            return listed;
        }
        if (listed.ok()) {
            const auto match = std::find_if(
                all.begin(), all.end(), [&](const GuestWindow& w) { return query->matches(w); });
            const qint64 waited = clock.elapsed();
            if (until == QLatin1String("appears") && match != all.end()) {
                return Outcome::done({{"window", match->to_json()}, {"waited_ms", waited}});
            }
            if (until == QLatin1String("disappears") && match == all.end()) {
                return Outcome::done({{"waited_ms", waited}});
            }
            if (until == QLatin1String("title_changes")) {
                if (!watched) {
                    if (match == all.end()) {
                        return Outcome::fail(Failure::NotFound,
                                             QStringLiteral("no window matches %1, so none has a "
                                                            "title to watch")
                                                 .arg(query->describe()));
                    }
                    watched = *match;
                } else {
                    const auto now =
                        std::find_if(all.begin(), all.end(),
                                     [&](const GuestWindow& w) { return w.hwnd == watched->hwnd; });
                    if (now == all.end()) {
                        return Outcome::fail(Failure::NotFound,
                                             QStringLiteral("%1 closed before its title changed")
                                                 .arg(window_word(*watched)));
                    }
                    if (now->title != watched->title) {
                        return Outcome::done({{"window", now->to_json()},
                                              {"from", watched->title.toStdString()},
                                              {"waited_ms", waited}});
                    }
                }
            }
        }
        if (clock.elapsed() >= limit.count()) {
            break;
        }
        Automation::pause(std::min(kPoll, limit - std::chrono::milliseconds(clock.elapsed())));
    }
    QString what;
    if (until == QLatin1String("appears")) {
        what = QStringLiteral("no window matched %1").arg(query->describe());
    } else if (until == QLatin1String("disappears")) {
        what = QStringLiteral("a window still matches %1").arg(query->describe());
    } else {
        what = watched ? QStringLiteral("the title of %1 did not change").arg(window_word(*watched))
                       : QStringLiteral("the agent did not list the windows");
    }
    return Outcome::fail(Failure::Timeout,
                         QStringLiteral("%1 within %2 ms").arg(what).arg(limit.count()));
}

Outcome Actions::assert_window(const json& args) {
    const ActionArgs in(args);
    QString why;
    const auto query = WindowQuery::from_json(query_of(args), &why);
    if (!query) {
        return Outcome::fail(Failure::Invalid, why);
    }
    QVector<GuestWindow> all;
    if (Outcome listed = automation_.windows(&all); !listed.ok()) {
        return listed;
    }
    const auto match = std::find_if(all.begin(), all.end(),
                                    [&](const GuestWindow& w) { return query->matches(w); });
    if (!in.boolean("exists").value_or(true)) {
        if (match == all.end()) {
            return Outcome::done();
        }
        return Outcome::fail(
            Failure::Refused,
            QStringLiteral("%1 matches %2").arg(window_word(*match), query->describe()));
    }
    if (match == all.end()) {
        return Outcome::fail(Failure::NotFound,
                             QStringLiteral("no window matches %1").arg(query->describe()));
    }
    if (const auto wanted = in.boolean("foreground")) {
        if (!match->foreground) {
            if (Outcome needed = automation_.need(linkproto::feature::kWindowRects,
                                                  QStringLiteral("checking the foreground window"));
                !needed.ok()) {
                return needed;
            }
        }
        if (match->foreground.value_or(false) != *wanted) {
            return Outcome::fail(Failure::Refused,
                                 (*wanted ? QStringLiteral("%1 is not the foreground window")
                                          : QStringLiteral("%1 is the foreground window"))
                                     .arg(window_word(*match)));
        }
    }
    const std::pair<const char*, bool> states[] = {{"minimized", match->minimized},
                                                   {"maximized", match->maximized}};
    for (const auto& [name, actual] : states) {
        if (const auto wanted = in.boolean(name); wanted && *wanted != actual) {
            return Outcome::fail(Failure::Refused,
                                 QStringLiteral("%1 is %2%3")
                                     .arg(window_word(*match),
                                          actual ? QString{} : QStringLiteral("not "),
                                          QLatin1String(name)));
        }
    }
    return Outcome::done({{"window", match->to_json()}});
}

Outcome Actions::key_press(const ActionArgs& args) {
    QString why;
    const auto chords = KeyNames::sequence(args.texts("keys"), &why);
    if (!chords) {
        return Outcome::fail(Failure::Invalid, why);
    }
    Keyboard::Timing timing;
    timing.hold = args.ms("hold_ms", timing.hold);
    timing.delay = args.ms("delay_ms", timing.delay);
    timing.repeat = static_cast<int>(args.integer("repeat", 1));
    return keyboard_.press(*chords, timing);
}

Outcome Actions::type_text(const ActionArgs& args, Timeout timeout) {
    const QString via = args.text("via", QStringLiteral("auto"));
    std::optional<std::chrono::milliseconds> delay;
    if (args.has("char_delay_ms")) {
        delay = args.ms("char_delay_ms", 0ms);
    }
    return keyboard_.type(args.text("text"),
                          via == QLatin1String("keys")    ? Keyboard::Via::Keys
                          : via == QLatin1String("agent") ? Keyboard::Via::Agent
                                                          : Keyboard::Via::Auto,
                          delay, timeout);
}

Outcome Actions::launch(const ActionArgs& args, Timeout timeout) {
    json params = {{"app_id", args.text("app_id").toStdString()}};
    if (args.has("args")) {
        params["args"] = args.text("args").toStdString();
    }
    if (args.has("session")) {
        params["session"] = args.integer("session", 0);
    }
    return automation_.call(linkproto::cmd::kLaunch, params,
                            timeout.value_or(std::chrono::milliseconds(30s)));
}

Outcome Actions::uia(const QString& action, const ActionArgs& args, Timeout timeout) {
    std::uint64_t hwnd = 0;
    if (Outcome found = hwnd_of(args.raw("window"), &hwnd); !found.ok()) {
        return found;
    }
    json params = {{"hwnd", hwnd}};
    const char* cmd = linkproto::cmd::kUiaTreeDump;
    if (action == QLatin1String("uia_invoke")) {
        cmd = linkproto::cmd::kUiaInvoke;
    } else if (action == QLatin1String("uia_set_value")) {
        cmd = linkproto::cmd::kUiaSetValue;
        params["value"] = args.text("value").toStdString();
    } else if (action == QLatin1String("uia_get_text")) {
        cmd = linkproto::cmd::kUiaGetText;
    }
    for (const char* key : {"selector", "max_chars", "max_depth"}) {
        if (args.has(key)) {
            params[key] = args.raw(key);
        }
    }
    Outcome done = automation_.call(cmd, params, timeout.value_or(Automation::kCallTimeout));
    if (done.failure == Failure::Refused && args.has("selector") &&
        done.error.contains(QLatin1String("no detail"))) {
        done.error = QStringLiteral("no element of window 0x%1 has the AutomationId or Name "
                                    "\"%2\", or it does not take %3")
                         .arg(QString::number(hwnd, 16), args.text("selector"),
                              action == QLatin1String("uia_invoke") ? QStringLiteral("invoke")
                                                                    : QStringLiteral("a value"));
    }
    return done;
}

}  // namespace lsw::host::services::automation
