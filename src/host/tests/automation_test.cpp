#include "fake_agent.hpp"
#include "fake_qmp.hpp"
#include "lsw/host/cli/command_line.hpp"
#include "lsw/host/cli/guest_access.hpp"
#include "lsw/host/link/agent_rpc_client.hpp"
#include "lsw/host/mcp/tool_result.hpp"
#include "lsw/host/mcp/tools/automation_tool.hpp"
#include "lsw/host/services/automation/action_specs.hpp"
#include "lsw/host/services/automation/actions.hpp"
#include "lsw/host/services/automation/automation.hpp"
#include "lsw/host/services/automation/display_layout.hpp"
#include "lsw/host/services/automation/guest_window.hpp"
#include "lsw/host/services/automation/key_names.hpp"
#include "lsw/host/services/automation/keyboard.hpp"
#include "lsw/host/services/automation/macro.hpp"
#include "lsw/host/services/automation/macro_runner.hpp"
#include "lsw/host/services/automation/tablet_mapping.hpp"
#include "lsw/host/services/automation/us_keyboard.hpp"
#include "lsw/host/services/automation/window_query.hpp"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QImage>
#include <QJsonArray>
#include <QTemporaryDir>
#include <cstdio>
#include <mutex>
#include <set>

using lsw::host::cli::CommandLine;
using lsw::host::cli::ExitCode;
using lsw::host::cli::GuestAccess;
using lsw::host::cli::Output;
using lsw::host::link::AgentRpcClient;
using lsw::host::mcp::AutomationTool;
using lsw::host::mcp::ToolResult;
using lsw::host::services::automation::Actions;
using lsw::host::services::automation::ActionSpecs;
using lsw::host::services::automation::Automation;
using lsw::host::services::automation::DisplayLayout;
using lsw::host::services::automation::GuestWindow;
using lsw::host::services::automation::Keyboard;
using lsw::host::services::automation::KeyNames;
using lsw::host::services::automation::Macro;
using lsw::host::services::automation::MacroRunner;
using lsw::host::services::automation::Outcome;
using lsw::host::services::automation::QmpChannel;
using lsw::host::services::automation::TabletMapping;
using lsw::host::services::automation::UsKeyboard;
using lsw::host::services::automation::WindowQuery;
using nlohmann::json;
using Failure = Outcome::Failure;

namespace {

int g_failures = 0;

void check(bool ok, const std::string& label) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", label.c_str());
    if (!ok) {
        ++g_failures;
    }
}

std::string str(const QString& text) {
    return text.toStdString();
}

const QStringList kAllFeatures = {"screenshot",  "display_layout", "type_text",   "window_focus",
                                  "window_move", "window_rects",   "boot_display"};

QByteArray png_of(QSize size, Qt::GlobalColor color) {
    QImage image(size, QImage::Format_RGB32);
    image.fill(color);
    QByteArray bytes;
    QBuffer buffer(&bytes);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return bytes;
}

// Windows as the fake agent sees it: windows, monitors, the pointer and what the agent lists in
// its features. The QEMU side moves the pointer through the tablet as Windows would if the
// tablet spans the virtual desktop, off by skew.
struct World {
    std::mutex mutex;
    QStringList features = kAllFeatures;
    QRect desktop{0, 0, 1920, 1080};
    QPoint cursor{0, 0};
    QPoint skew{0, 0};
    std::vector<json> windows;
    int lists = 0;
    // From this list on, Paint is a window too.
    int paint_from = -1;
    QSize boot{0, 0};
    bool type_refuses = false;

    void serve(FakeAgent& agent) {
        agent.on("system_info", [this](const json&) {
            const std::lock_guard lock{mutex};
            json list = json::array();
            for (const auto& feature : features) {
                list.push_back(str(feature));
            }
            return json{{"os", "Windows 11"}, {"features", list}};
        });
        agent.on("display_layout", [this](const json&) {
            const std::lock_guard lock{mutex};
            return json{{"ok", true},
                        {"virtual",
                         {{"x", desktop.x()},
                          {"y", desktop.y()},
                          {"width", desktop.width()},
                          {"height", desktop.height()}}},
                        {"screens",
                         {{{"name", "\\\\.\\DISPLAY1"},
                           {"primary", true},
                           {"x", 0},
                           {"y", 0},
                           {"width", 1920},
                           {"height", 1080},
                           {"dpi", 96},
                           {"scale_percent", 100},
                           {"adapter", "LSW Display"},
                           {"basic_display", false}}}},
                        {"cursor", {{"x", cursor.x()}, {"y", cursor.y()}}},
                        {"input_desktop", "Default"}};
        });
        agent.on("list_windows", [this](const json&) {
            const std::lock_guard lock{mutex};
            json rows = json::array();
            for (const auto& window : windows) {
                rows.push_back(window);
            }
            if (paint_from >= 0 && lists >= paint_from) {
                rows.push_back({{"hwnd", 0x303},
                                {"pid", 60},
                                {"root_pid", 60},
                                {"title", "Untitled - Paint"},
                                {"exe_path", "C:\\Windows\\mspaint.exe"},
                                {"x", 10},
                                {"y", 10},
                                {"width", 400},
                                {"height", 300}});
            }
            ++lists;
            return json{{"windows", rows}};
        });
        agent.on("window_command", [](const json& params) {
            json reply = {{"ok", true}};
            if (params.value("command", std::string{}) == "focus") {
                reply["foreground"] = params["hwnd"];
            }
            if (params.value("command", std::string{}) == "move") {
                reply["x"] = params.value("x", 100);
                reply["y"] = params.value("y", 50);
                reply["width"] = params.value("width", 800);
                reply["height"] = params.value("height", 600);
            }
            return reply;
        });
        agent.on("close_window", [](const json&) { return json{{"ok", true}}; });
        agent.on("screenshot", [](const json& params) {
            const QByteArray image = png_of({4, 3}, Qt::red);
            return json{{"ok", true},
                        {"format", "png"},
                        {"width", 4},
                        {"height", 3},
                        {"x", params.contains("window") ? 100 : 0},
                        {"y", 0},
                        {"source_width", 4},
                        {"source_height", 3},
                        {"data", image.toBase64().toStdString()}};
        });
        agent.on("type_text", [this](const json& params) {
            const std::lock_guard lock{mutex};
            if (type_refuses) {
                return json{{"ok", false}, {"error", "the input desktop is Winlogon"}};
            }
            return json{{"ok", true},
                        {"sent", QString::fromStdString(params["text"].get<std::string>()).size()}};
        });
        agent.on("clipboard_get", [](const json&) { return json{{"text", "copied"}}; });
        agent.on("clipboard_set", [](const json&) { return json{{"ok", true}}; });
        agent.on("launch", [](const json&) { return json{{"ok", true}, {"pid", 77}}; });
        agent.on("uia_invoke", [](const json&) { return json{{"ok", false}}; });
        agent.on("uia_get_text", [](const json&) { return json{{"text", "hello"}}; });
    }

    QmpChannel::Answer qmp(const QJsonObject& command) {
        const std::lock_guard lock{mutex};
        QmpChannel::Answer answer;
        answer.state = QmpChannel::Answer::State::Done;
        const QString execute = command.value(QStringLiteral("execute")).toString();
        const QJsonObject arguments = command.value(QStringLiteral("arguments")).toObject();
        if (execute == QLatin1String("input-send-event")) {
            QPoint tablet = TabletMapping(desktop).to_tablet(cursor - skew);
            bool moved = false;
            for (const auto& value : arguments.value(QStringLiteral("events")).toArray()) {
                const auto event = value.toObject();
                const auto data = event.value(QStringLiteral("data")).toObject();
                if (event.value(QStringLiteral("type")).toString() == QLatin1String("abs")) {
                    const int at = data.value(QStringLiteral("value")).toInt();
                    if (data.value(QStringLiteral("axis")).toString() == QLatin1String("x")) {
                        tablet.setX(at);
                    } else {
                        tablet.setY(at);
                    }
                    moved = true;
                }
            }
            if (moved) {
                cursor = TabletMapping(desktop).to_pixel(tablet) + skew;
            }
        } else if (execute == QLatin1String("qom-list")) {
            QJsonArray children{QJsonObject{{QStringLiteral("name"), QStringLiteral("type")}}};
            if (!boot.isEmpty()) {
                children.append(
                    QJsonObject{{QStringLiteral("name"), QStringLiteral("lsw-boot")},
                                {QStringLiteral("type"), QStringLiteral("child<ramfb>")}});
            }
            answer.value = children;
        } else if (execute == QLatin1String("screendump")) {
            if (boot.isEmpty()) {
                answer.state = QmpChannel::Answer::State::Refused;
                answer.error = QStringLiteral("Device 'lsw-boot' not found");
            } else {
                QImage picture(boot, QImage::Format_RGB32);
                picture.fill(Qt::blue);
                picture.save(arguments.value(QStringLiteral("filename")).toString(), "PPM");
            }
        }
        return answer;
    }

    void add_windows() {
        windows = {
            {{"hwnd", 0x101},
             {"pid", 40},
             {"root_pid", 40},
             {"title", "Untitled - Notepad"},
             {"exe_path", "C:\\Windows\\System32\\notepad.exe"},
             {"x", 100},
             {"y", 50},
             {"width", 800},
             {"height", 600},
             {"client_x", 108},
             {"client_y", 81},
             {"minimized", false},
             {"maximized", false},
             {"foreground", true}},
            {{"hwnd", 0x202},
             {"pid", 50},
             {"root_pid", 30},
             {"title", "Settings"},
             {"exe_path", "C:\\Windows\\ImmersiveControlPanel\\SystemSettings.exe"},
             {"x", 0},
             {"y", 0},
             {"width", 1000},
             {"height", 700},
             {"client_x", 0},
             {"client_y", 0},
             {"minimized", true},
             {"maximized", false},
             {"foreground", false}},
        };
    }
};

// One fake guest: the agent, QEMU and the automation over them.
struct Guest {
    World world;
    FakeAgent agent;
    FakeQmp qmp;
    AgentRpcClient rpc;
    QTemporaryDir files;
    Automation automation{rpc, qmp, files.path()};
    Actions actions{automation};

    Guest() {
        world.add_windows();
        world.serve(agent);
        qmp.on([this](const QJsonObject& command) { return world.qmp(command); });
        rpc.set_target(1, agent.port());
    }

    json last(const std::string& cmd) const {
        const auto all = agent.requests();
        for (auto it = all.rbegin(); it != all.rend(); ++it) {
            if (it->first == cmd) {
                return it->second;
            }
        }
        return nullptr;
    }
};

std::uint16_t closed_port() {
    FakeAgent gone;
    return gone.port();
}

void key_names_tests() {
    bool all = true;
    for (const auto& qcode : KeyNames::qcodes()) {
        // QEMU's own menu is a key Windows ignores: the name means the context menu key.
        if (qcode != QLatin1String("menu") && KeyNames::qcode(qcode) != qcode) {
            all = false;
            std::printf("     %s does not name itself\n", str(qcode).c_str());
        }
    }
    check(all, "every QEMU qcode names its key");
    check(KeyNames::qcodes().contains("f24") && KeyNames::qcodes().contains("kp_enter") &&
              KeyNames::qcodes().contains("audiomute") && KeyNames::qcodes().contains("meta_r"),
          "the table has F24, the numpad, media keys and both Windows keys");
    const std::vector<std::pair<const char*, const char*>> names = {
        {"win", "meta_l"},
        {"Windows", "meta_l"},
        {"rwin", "meta_r"},
        {"Enter", "ret"},
        {"ESC", "esc"},
        {"PageDown", "pgdn"},
        {"page_up", "pgup"},
        {"numpad5", "kp_5"},
        {"menu", "compose"},
        {"F12", "f12"},
        {"-", "minus"},
        {" ", "spc"},
        {"space", "spc"},
        {"PrtSc", "print"},
        {"AltGr", "alt_r"},
        {"Ctrl", "ctrl"},
        {"right-ctrl", "ctrl_r"},
        {"Delete", "delete"},
        {"del", "delete"},
        {"arrow-up", "up"},
        {"Tab", "tab"},
        {"plus", "kp_add"},
        {"=", "equal"},
        {"/", "slash"},
        {"caps lock", "caps_lock"},
        {"mute", "audiomute"},
        {"Pause", "pause"},
        {"A", "a"},
        {"7", "7"},
        {"backtick", "grave_accent"},
    };
    for (const auto& [name, qcode] : names) {
        check(KeyNames::qcode(QString::fromUtf8(name)) == QString::fromUtf8(qcode),
              std::string("\"") + name + "\" is " + qcode);
    }
    bool aliases = true;
    for (const auto& line : KeyNames::aliases()) {
        const QString qcode = line.section(QLatin1Char('('), 1).chopped(1);
        for (const auto& name : line.section(QLatin1Char(' '), 0, 0).split(QLatin1Char('/'))) {
            aliases = aliases && KeyNames::qcode(name) == qcode;
        }
    }
    check(aliases, "every alias names its key");
    check(!KeyNames::qcode(QStringLiteral("hyper")), "an unknown name is none");

    QString why;
    check(KeyNames::chord(QStringLiteral("ctrl+shift+esc"), &why) ==
              QStringList({"ctrl", "shift", "esc"}),
          "ctrl+shift+esc");
    check(KeyNames::chord(QStringLiteral("Win+R"), &why) == QStringList({"meta_l", "r"}), "win+r");
    check(KeyNames::chord(QStringLiteral("alt + F4"), &why) == QStringList({"alt", "f4"}),
          "alt + F4 with spaces in the chord");
    check(!KeyNames::chord(QStringLiteral("ctrl++"), &why) && why.contains("plus"),
          "ctrl++ says the numpad's + is plus");
    check(!KeyNames::chord(QStringLiteral("ctrl+hyper"), &why) && why.contains("\"hyper\""),
          "an unknown key is named: " + str(why));
    check(!KeyNames::chord(QStringLiteral("ctrl+control"), &why) && why.contains("twice"),
          "a key twice in a chord");
    const auto chords =
        KeyNames::sequence({QStringLiteral("ctrl+a ctrl+c"), QStringLiteral("alt+tab")}, &why);
    check(chords && chords->size() == 3 && chords->at(2) == QStringList({"alt", "tab"}),
          "a sequence splits on spaces and list entries");
    const auto space = KeyNames::sequence({QStringLiteral(" ")}, &why);
    check(space && space->size() == 1 && space->front() == QStringList({"spc"}),
          "a lone space is the space bar");
    check(!KeyNames::sequence({QStringLiteral("  ")}, &why), "only spaces is no key");
}

void us_keyboard_tests() {
    const auto plan = UsKeyboard::plan(QStringLiteral("Hi!\r\n\t\u00e9\u20ac\U0001F600\u00e9"));
    QStringList strokes;
    for (const auto& stroke : plan.strokes) {
        strokes << (stroke.shift ? QStringLiteral("S-") : QString{}) + stroke.qcode;
    }
    check(strokes == QStringList({"S-h", "i", "S-1", "ret", "tab"}),
          "letters, shifted symbols, one ret for CR LF, tab: " + str(strokes.join(' ')));
    check(plan.skipped == QStringLiteral("\u00e9\u20ac\U0001F600"),
          "what a US keyboard cannot type is skipped, each once");
    const auto quote = UsKeyboard::stroke(QLatin1Char('"'));
    check(quote && quote->qcode == "apostrophe" && quote->shift, "\" is shift+apostrophe");
    const auto tilde = UsKeyboard::stroke(QLatin1Char('~'));
    check(tilde && tilde->qcode == "grave_accent" && tilde->shift, "~ is shift+grave_accent");
}

void tablet_mapping_tests() {
    const TabletMapping one(QRect(0, 0, 1920, 1080));
    check(one.to_tablet({0, 0}) == QPoint(8, 15), "the first pixel is the middle of its cell");
    check(one.to_tablet({1919, 1079}) == QPoint(32759, 32752), "the last pixel");
    bool round = true;
    for (int x = 0; x < 1920; ++x) {
        round = round && one.to_pixel(one.to_tablet({x, x % 1080})) == QPoint(x, x % 1080);
    }
    check(round, "every pixel of 1920x1080 maps back to itself");
    check(one.to_tablet({-50, 5000}) == QPoint(0, 32767), "outside is clamped to the axes");
    const TabletMapping two(QRect(-1280, -200, 3200, 1280));
    bool round_two = true;
    for (const QPoint p : {QPoint(-1280, -200), QPoint(0, 0), QPoint(1919, 1079), QPoint(-1, 5)}) {
        round_two = round_two && two.to_pixel(two.to_tablet(p)) == p;
    }
    check(round_two, "a desktop left of and above the primary monitor maps back");
    check(two.contains({-1280, -200}) && !two.contains({1920, 0}), "contains");
    const auto layout = DisplayLayout::from_json(
        {{"virtual", {{"x", -1280}, {"y", -200}, {"width", 3200}, {"height", 1280}}},
         {"screens", json::array()}});
    check(layout && TabletMapping::over_desktop(*layout).span() == QRect(-1280, -200, 3200, 1280),
          "the tablet spans the virtual desktop");
}

void model_tests() {
    const auto layout = DisplayLayout::from_json(
        {{"ok", true},
         {"virtual", {{"x", 0}, {"y", 0}, {"width", 3840}, {"height", 1080}}},
         {"screens",
          {{{"name", "A"},
            {"primary", true},
            {"x", 0},
            {"y", 0},
            {"width", 1920},
            {"height", 1080},
            {"scale_percent", 125}},
           {{"name", "B"}, {"x", 1920}, {"y", 0}, {"width", 1920}, {"height", 1080}}}},
         {"cursor", {{"x", 5}, {"y", 6}}},
         {"input_desktop", "Winlogon"}});
    check(layout && layout->screens.size() == 2 && layout->screens[0].primary &&
              layout->screens[0].scale_percent == 125 && layout->cursor == QPoint(5, 6) &&
              layout->input_desktop == "Winlogon",
          "a display layout reads");
    check(!DisplayLayout::from_json({{"screens", json::array()}}),
          "a layout without a virtual desktop does not read");

    const auto fresh = GuestWindow::from_json({{"hwnd", 0x101},
                                               {"pid", 4},
                                               {"title", "T"},
                                               {"x", 10},
                                               {"y", 20},
                                               {"width", 300},
                                               {"height", 200},
                                               {"client_x", 18},
                                               {"client_y", 51},
                                               {"foreground", true}});
    check(fresh && fresh->bounds == QRect(10, 20, 300, 200) &&
              fresh->client_origin == QPoint(18, 51) && fresh->foreground == true,
          "a window with rects reads");
    const auto old = GuestWindow::from_json({{"hwnd", 7},
                                             {"pid", 4},
                                             {"screen_x", 1},
                                             {"screen_y", 2},
                                             {"client_w", 3},
                                             {"client_h", 4}});
    check(old && old->bounds == QRect(1, 2, 3, 4) && !old->client_origin && !old->foreground,
          "an old agent's window reads its frame from screen_x and client_w");
    check(!GuestWindow::from_json({{"title", "no hwnd"}}), "a row without hwnd is no window");

    GuestWindow notepad;
    notepad.hwnd = 0x101;
    notepad.pid = 40;
    notepad.root_pid = 12;
    notepad.title = QStringLiteral("Untitled - Notepad");
    notepad.exe_path = QStringLiteral("C:\\Windows\\System32\\notepad.exe");
    QString why;
    const auto matches = [&](const json& query) {
        const auto q = WindowQuery::from_json(query, &why);
        return q && q->matches(notepad);
    };
    check(matches({{"title", "NOTEPAD"}}), "title is a substring in any case");
    check(matches({{"title_regex", "^Untitled - \\w+$"}}), "title_regex");
    check(!matches({{"title_regex", "^notepad"}}), "title_regex is as given");
    check(matches({{"exe", "notepad"}}) && matches({{"exe", "Notepad.EXE"}}) &&
              matches({{"exe", "System32\\notepad"}}),
          "exe by name, with or without .exe, or part of the path");
    check(!matches({{"exe", "note"}}), "exe is the whole name");
    check(matches({{"pid", 12}}) && matches({{"pid", 40}}), "pid or the process that started it");
    check(matches({{"title", "notepad"}, {"exe", "notepad"}}) &&
              !matches({{"title", "notepad"}, {"pid", 99}}),
          "every condition must hold");
    check(!WindowQuery::from_json({{"title_regex", "("}}, &why) && why.contains("title_regex"),
          "a bad regex is an error: " + str(why));
}

void action_specs_tests() {
    const auto invalid = [](const char* action, const json& args) {
        return ActionSpecs::validate(QString::fromLatin1(action), args);
    };
    QString why = invalid("fly", json::object());
    check(why.contains("no action is named fly") && why.contains("uia_tree_dump"),
          "an unknown action is named, with the known ones");
    why = invalid("key_press", {{"keys", "a"}, {"keyz", 1}});
    check(why.contains("key_press has no field keyz") && why.contains("hold_ms"),
          "an unknown field is named, with the known ones: " + str(why));
    check(invalid("key_press", json::object()) == "key_press needs keys", "a required field");
    check(invalid("key_press", {{"keys", "ctrl+hyper"}}).contains("hyper"),
          "key names are checked before anything runs");
    check(invalid("mouse", {{"command", "fly"}}).contains("is one of"), "choices");
    check(invalid("mouse", {{"command", "click"}, {"x", 1}}).contains("x and y go together"),
          "x without y");
    check(invalid("mouse", {{"command", "drag"}, {"x", 1}, {"y", 1}}).contains("to_x"),
          "drag needs its end");
    check(invalid("mouse", {{"command", "click"}, {"x", 1}, {"y", 1}, {"coordinates", "client"}})
              .contains("need window"),
          "client coordinates need a window");
    check(invalid("mouse", {{"command", "scroll"}, {"count", 2}}).contains("count is for click"),
          "count is for click");
    check(invalid("mouse", {{"command", "scroll"}, {"direction", "left"}, {"amount", 3}}).isEmpty(),
          "a scroll");
    check(invalid("window_action", {{"window", 5}, {"command", "move"}}).contains("move needs"),
          "move needs a coordinate");
    check(invalid("window_action", {{"window", 5}, {"command", "minimize"}, {"x", 1}})
              .contains("are for move"),
          "coordinates are for move");
    check(invalid("screenshot", {{"source", "boot"}, {"window", 5}})
              .contains("not for the boot screen"),
          "a boot screenshot has no window");
    check(invalid("screenshot", {{"rect", {{"x", 0}, {"y", 0}, {"width", 0}, {"height", 5}}}})
              .contains("above 0"),
          "an empty region");
    check(invalid("wait_window", {{"until", "appears"}}).contains("appears needs"),
          "appears needs a condition");
    check(invalid("wait", {{"ms", 700000}}).contains("at most"), "a bound");
    check(invalid("window_action", {{"window", {{"titel", "x"}}}, {"command", "close"}})
              .contains("titel"),
          "an unknown window condition is named");
    check(invalid("type_text", {{"text", "$5"}}).isEmpty(),
          "outside a macro, a text that starts with $ is that text");

    const QSet<QString> captures{QStringLiteral("editor")};
    const auto step = [&](const char* action, const json& args) {
        return ActionSpecs::validate_step(QString::fromLatin1(action), args, captures);
    };
    check(step("window_action", {{"window", "$editor"}, {"command", "focus"}}).isEmpty(),
          "a capture stands for a window");
    check(step("find_windows", {{"pid", "$editor.pid"}}).isEmpty(),
          "a capture's field stands for an integer");
    why = step("window_action", {{"window", "$other"}, {"command", "focus"}});
    check(why.contains("$other") && why.contains("$$"), "an unknown capture is named: " + str(why));
    check(step("window_action", {{"window", {{"title", "$nobody"}}}, {"command", "focus"}})
              .contains("$nobody"),
          "captures inside a window query are checked");
    check(step("type_text", {{"text", "$$5"}}).isEmpty(), "$$ is a text that starts with $");
    check(step("wait", {{"ms", "$$5"}}).contains("integer"),
          "$$ makes a text, not a capture, so it is checked as one");

    check(
        !ActionSpecs::needs_agent("key_press", {{"keys", "a"}}) &&
            !ActionSpecs::needs_agent("wait", {{"ms", 1}}) &&
            !ActionSpecs::needs_agent("screenshot", {{"source", "boot"}}) &&
            !ActionSpecs::needs_agent("mouse", {{"command", "click"}, {"coordinates", "tablet"}}) &&
            !ActionSpecs::needs_agent("type_text", {{"text", "a"}}),
        "keys, waits, the boot screen, tablet clicks and typing need no agent");
    check(ActionSpecs::needs_agent("screenshot", json::object()) &&
              ActionSpecs::needs_agent("mouse", {{"command", "click"}}) &&
              ActionSpecs::needs_agent("type_text", {{"text", "a"}, {"via", "agent"}}) &&
              ActionSpecs::needs_agent("find_windows", json::object()),
          "desktop screenshots, desktop clicks, agent typing and windows need it");

    bool schemas = true;
    for (const auto& spec : ActionSpecs::all()) {
        const json schema = ActionSpecs::schema(spec);
        schemas = schemas && schema["type"] == "object" &&
                  schema["additionalProperties"] == false &&
                  schema["properties"].size() == static_cast<std::size_t>(spec.fields.size());
    }
    check(schemas, "every action has a closed object schema with all its fields");
    const json keys = ActionSpecs::schema(*ActionSpecs::find("key_press"));
    check(keys["required"] == json::array({"keys"}) &&
              keys["properties"]["keys"]["anyOf"].size() == 2,
          "key_press takes keys as a text or a list");
    const json mouse = ActionSpecs::schema(*ActionSpecs::find("mouse"));
    check(mouse["properties"]["command"]["enum"].dump().find("drag") != std::string::npos &&
              mouse["properties"]["window"].contains("anyOf"),
          "mouse's schema lists its commands and takes a window");
}

void macro_parse_tests() {
    QString why;
    auto macro = Macro::parse(json::parse(R"([
        {"action": "find_windows", "title": "notepad", "as": "editor"},
        {"action": "window_action", "window": "$editor", "command": "focus", "retries": 2,
         "retry_delay_ms": 10, "delay_after_ms": 5, "timeout_ms": 3000},
        {"action": "wait_window", "title": "Paint", "timeout_ms": 50, "comment": "why"}
    ])"),
                              &why);
    check(macro && macro->steps.size() == 3 && macro->stop_on_error && !macro->screenshot_on_error,
          "a list of steps parses: " + str(why));
    if (macro) {
        const auto& focus = macro->steps[1];
        check(focus.index == 2 && focus.retries == 2 && focus.retry_delay.count() == 10 &&
                  focus.delay_after.count() == 5 && focus.timeout &&
                  focus.timeout->count() == 3000 && !focus.args.contains("retries") &&
                  focus.args["window"] == "$editor",
              "a step's own fields are taken out of its action's");
        check(macro->steps[0].as == "editor", "as");
        check(macro->steps[2].args["timeout_ms"] == 50 && !macro->steps[2].timeout,
              "wait_window keeps its timeout_ms");
    }
    macro = Macro::parse({{"steps", {{{"action", "wait"}, {"ms", 1}}}},
                          {"stop_on_error", false},
                          {"screenshot_on_error", true},
                          {"output_dir", "/tmp/x"}},
                         &why);
    check(macro && !macro->stop_on_error && macro->screenshot_on_error &&
              macro->output_dir == "/tmp/x",
          "an object with steps parses");

    const auto error_of = [&](const json& document) {
        why.clear();
        return Macro::parse(document, &why) ? QString{} : why;
    };
    check(error_of({{{"action", "wait"}, {"ms", 1}}, {{"action", "fly"}}})
              .startsWith("step 2: no action is named fly"),
          "an unknown action names its step");
    why = error_of({{{"action", "key_press"}, {"keys", "a"}, {"hold", 5}}});
    check(why.startsWith("step 1 (key_press): key_press has no field hold"),
          "an unknown field names its step: " + str(why));
    check(error_of({{{"action", "window_action"}, {"window", "$editor"}, {"command", "focus"}},
                    {{"action", "find_windows"}, {"as", "editor"}}})
              .contains("$editor"),
          "a capture is known only after the step that makes it");
    check(error_of({{{"action", "wait"}, {"ms", 1}, {"retries", 101}}})
              .contains("retries is from 0 to 100"),
          "retries' bound");
    check(error_of({{{"action", "wait"}, {"ms", 1}, {"as", "2x"}}}).contains("as is a name"),
          "as is a name");
    check(error_of(json::array()).contains("no steps"), "no steps");
    check(error_of({{"steps", {{{"action", "wait"}, {"ms", 1}}}}, {"stop", true}})
              .contains("no field stop"),
          "an unknown macro field");
    check(error_of({{{"ms", 1}}}).contains("needs an action"), "a step without action");
    check(error_of("text").contains("list of steps"), "not a macro at all");
    check(Macro::reference().contains("Actions:") && Macro::reference().contains("uia_tree_dump") &&
              Macro::reference().contains("retries"),
          "the reference tells the step fields and every action");
}

void input_tests() {
    Guest g;
    auto r =
        g.actions.run("key_press", {{"keys", "ctrl+shift+esc"}, {"hold_ms", 0}, {"delay_ms", 0}});
    check(r.ok() && g.qmp.events() == QStringList({"+ctrl +shift +esc", "-esc -shift -ctrl"}),
          "a chord goes down in order and up in reverse: " + str(g.qmp.events().join(" | ")));
    check(g.agent.requests().empty(), "keys do not ask the agent");
    g.qmp.clear();
    r = g.actions.run(
        "key_press",
        {{"keys", {"win+r", "alt+f4"}}, {"hold_ms", 0}, {"delay_ms", 0}, {"repeat", 2}});
    check(r.ok() && g.qmp.events().size() == 8 && g.qmp.events()[0] == "+meta_l +r" &&
              r.detail["keys"] == json::array({"meta_l+r", "alt+f4"}),
          "a sequence, repeated");

    FakeQmp off;
    off.set_off(true);
    Automation offline(g.rpc, off, g.files.path());
    Actions off_actions(offline);
    r = off_actions.run("key_press", {{"keys", "a"}});
    check(r.failure == Failure::Offline && r.error == "the VM is off", "keys with the VM off");

    g.qmp.clear();
    r = g.actions.run("mouse", {{"command", "click"}, {"x", 100}, {"y", 200}, {"hold_ms", 0}});
    const QPoint tablet = TabletMapping(QRect(0, 0, 1920, 1080)).to_tablet({100, 200});
    check(r.ok() && g.qmp.events() ==
                        QStringList({QStringLiteral("x=%1 y=%2").arg(tablet.x()).arg(tablet.y()),
                                     "+left", "-left"}),
          "a click moves, then presses and releases in separate events: " +
              str(g.qmp.events().join(" | ")));
    check(r.detail["desktop"] == json({{"x", 100}, {"y", 200}}) &&
              r.detail["cursor"] == json({{"x", 100}, {"y", 200}}) && !r.detail.contains("warning"),
          "the pointer is read back where it was sent: " + r.detail.dump());

    {
        const std::lock_guard lock{g.world.mutex};
        g.world.skew = QPoint(9, 0);
    }
    r = g.actions.run("mouse", {{"command", "move"}, {"x", 300}, {"y", 300}});
    check(r.ok() && r.detail.contains("warning") &&
              r.detail["warning"].get<std::string>().find("not at 300,300") != std::string::npos,
          "a pointer Windows put elsewhere is a warning");
    {
        const std::lock_guard lock{g.world.mutex};
        g.world.skew = QPoint(0, 0);
    }

    g.qmp.clear();
    r = g.actions.run("mouse", {{"command", "click"}, {"count", 2}, {"hold_ms", 0}});
    check(r.ok() && g.qmp.events() == QStringList({"+left", "-left", "+left", "-left"}),
          "a double click where the pointer is");
    g.qmp.clear();
    r = g.actions.run(
        "mouse",
        {{"command", "click"}, {"button", "right"}, {"modifiers", "ctrl+shift"}, {"hold_ms", 0}});
    check(r.ok() &&
              g.qmp.events() == QStringList({"+ctrl +shift", "+right", "-right", "-shift -ctrl"}),
          "modifiers are held around the click");
    g.qmp.clear();
    r = g.actions.run("mouse", {{"command", "drag"},
                                {"x", 0},
                                {"y", 0},
                                {"to_x", 400},
                                {"to_y", 0},
                                {"steps", 4},
                                {"hold_ms", 0}});
    const auto events = g.qmp.events();
    check(r.ok() && events.size() == 7 && events[1] == "+left" && events[6] == "-left" &&
              events[5] == QStringLiteral("x=%1 y=%2")
                               .arg(TabletMapping(QRect(0, 0, 1920, 1080)).to_tablet({400, 0}).x())
                               .arg(TabletMapping(QRect(0, 0, 1920, 1080)).to_tablet({400, 0}).y()),
          "a drag presses, moves in steps and releases at its end: " + str(events.join(" | ")));
    g.qmp.clear();
    r = g.actions.run("mouse", {{"command", "scroll"}, {"direction", "left"}, {"amount", 2}});
    check(r.ok() && g.qmp.events() == QStringList({"+shift", "+wheel-up -wheel-up",
                                                   "+wheel-up -wheel-up", "-shift"}),
          "a scroll to the left is shift and the wheel");
    g.qmp.clear();
    r = g.actions.run("mouse", {{"command", "scroll"}, {"amount", 3}});
    check(r.ok() && g.qmp.events().size() == 3 && g.qmp.events()[0] == "+wheel-down -wheel-down",
          "a scroll down by notches");

    const int layouts = g.agent.count("display_layout");
    g.qmp.clear();
    r = g.actions.run("mouse",
                      {{"command", "move"}, {"x", 16384}, {"y", 100}, {"coordinates", "tablet"}});
    check(r.ok() && g.qmp.events() == QStringList({"x=16384 y=100"}) &&
              g.agent.count("display_layout") == layouts,
          "tablet coordinates go as they are, without the agent");
    r = g.actions.run("mouse",
                      {{"command", "move"}, {"x", 40000}, {"y", 0}, {"coordinates", "tablet"}});
    check(r.failure == Failure::Invalid, "tablet coordinates past 32767");
    r = g.actions.run("mouse", {{"command", "move"}, {"x", 5000}, {"y", 0}});
    check(r.failure == Failure::Invalid && r.error.contains("outside"),
          "a point off the desktop: " + str(r.error));

    g.qmp.clear();
    r = g.actions.run("mouse", {{"command", "move"},
                                {"x", 5},
                                {"y", 5},
                                {"coordinates", "client"},
                                {"window", {{"title", "notepad"}}}});
    check(r.ok() && r.detail["desktop"] == json({{"x", 113}, {"y", 86}}),
          "client coordinates count from the client area");
    r = g.actions.run(
        "mouse",
        {{"command", "move"}, {"x", 5}, {"y", 5}, {"coordinates", "window"}, {"window", 0x101}});
    check(r.ok() && r.detail["desktop"] == json({{"x", 105}, {"y", 55}}),
          "window coordinates count from its frame");
    r = g.actions.run("mouse", {{"command", "move"},
                                {"x", 5},
                                {"y", 5},
                                {"coordinates", "window"},
                                {"window", {{"title", "settings"}}}});
    check(r.failure == Failure::Invalid && r.error.contains("minimized"),
          "a minimized window has no place to click");
    r = g.actions.run("mouse", {{"command", "move"},
                                {"x", 5},
                                {"y", 5},
                                {"coordinates", "window"},
                                {"window", {{"title", "nothing"}}}});
    check(r.failure == Failure::NotFound, "no such window");

    r = g.actions.run("mouse",
                      {{"command", "click"}, {"x", 10}, {"y", 10}, {"coordinates", "boot"}});
    check(r.failure == Failure::NoBootScreen && r.error.contains("lsw-boot"),
          "boot coordinates without a boot screen: " + str(r.error));
    {
        const std::lock_guard lock{g.world.mutex};
        g.world.boot = QSize(800, 600);
    }
    g.qmp.clear();
    r = g.actions.run("mouse",
                      {{"command", "move"}, {"x", 400}, {"y", 300}, {"coordinates", "boot"}});
    const QPoint boot = TabletMapping(QRect(0, 0, 800, 600)).to_tablet({400, 300});
    check(r.ok() &&
              g.qmp.events().contains(QStringLiteral("x=%1 y=%2").arg(boot.x()).arg(boot.y())) &&
              r.detail["boot"] == json({{"x", 400}, {"y", 300}}),
          "boot coordinates map over the boot screen");
}

void typing_tests() {
    Guest g;
    auto r =
        g.actions.run("type_text", {{"text", "Hi \u00e9"}, {"via", "keys"}, {"char_delay_ms", 5}});
    check(r.ok() && g.qmp.events() == QStringList({"+shift +h -h -shift", "+i -i", "+spc -spc"}) &&
              r.detail["via"] == "keys" && r.detail["sent"] == 3 &&
              r.detail["skipped"] == "\u00e9" && r.detail.contains("warning"),
          "typing with keys says what it skipped: " + r.detail.dump());
    check(g.agent.count("type_text") == 0, "typing with keys does not ask the agent");

    g.qmp.clear();
    r = g.actions.run("type_text", {{"text", "h\u00e9llo"}});
    check(r.ok() && r.detail["via"] == "agent" && r.detail["sent"] == 5 && g.qmp.events().empty() &&
              g.last("type_text")["text"] == "h\u00e9llo",
          "typing goes through an agent that can");

    r = g.actions.run("type_text",
                      {{"text", "abcdefg"}, {"via", "agent"}, {"char_delay_ms", 2000}});
    check(r.ok() && r.detail["sent"] == 7 && g.agent.count("type_text") == 4 &&
              g.last("type_text")["text"] == "g",
          "text the agent would refuse at its pace goes in parts");
    check(Keyboard::parts(QStringLiteral("a\U0001F600b"), std::chrono::milliseconds(3000)) ==
                  QStringList({"a", "\U0001F600", "b"}) &&
              Keyboard::parts(QStringLiteral("a\r\nb"), std::chrono::milliseconds(3000)) ==
                  QStringList({"a", "\r\n", "b"}) &&
              Keyboard::parts(QStringLiteral("abc"), std::chrono::milliseconds(0)) ==
                  QStringList({"abc"}),
          "parts never cut a character or a line break");

    {
        const std::lock_guard lock{g.world.mutex};
        g.world.type_refuses = true;
    }
    g.qmp.clear();
    r = g.actions.run("type_text", {{"text", "ok"}, {"char_delay_ms", 5}});
    check(r.ok() && r.detail["via"] == "keys" && r.detail.contains("fallback") &&
              g.qmp.events().size() == 2,
          "when the agent refuses, the keys type it: " + r.detail.dump());
    r = g.actions.run("type_text", {{"text", "ok"}, {"via", "agent"}});
    check(r.failure == Failure::Refused && r.error.contains("Winlogon"),
          "via agent, a refusal is the error");

    Guest old;
    {
        const std::lock_guard lock{old.world.mutex};
        old.world.features = {};
    }
    r = old.actions.run("type_text", {{"text", "ok"}, {"char_delay_ms", 5}});
    check(r.ok() && r.detail["via"] == "keys" && old.agent.count("type_text") == 0,
          "an agent without type_text: the keys type it");
    r = old.actions.run("type_text", {{"text", "ok"}, {"via", "agent"}});
    check(r.failure == Failure::TooOld && r.error.contains("type_text") &&
              r.error.contains("Update the guest agent"),
          "via agent on an old agent names the feature and the update: " + str(r.error));
}

void screenshot_and_window_tests() {
    Guest g;
    const QString file = QDir(g.files.path()).filePath(QStringLiteral("shots/desk.png"));
    auto r = g.actions.run("screenshot", {{"save", str(file)}, {"max_width", 640}});
    QFile saved(file);
    check(r.ok() && r.image && r.image->mime_type() == "image/png" && r.image->width == 4 &&
              saved.open(QIODevice::ReadOnly) && saved.readAll() == r.image->data &&
              r.detail["file"] == str(file) && g.last("screenshot")["max_width"] == 640,
          "a desktop screenshot, saved: " + r.detail.dump());
    r = g.actions.run("screenshot", {{"window", {{"exe", "notepad"}}},
                                     {"rect", {{"x", 1}, {"y", 2}, {"width", 3}, {"height", 4}}}});
    check(r.ok() && g.last("screenshot")["window"] == 0x101 &&
              g.last("screenshot")["rect"]["width"] == 3 && r.detail["x"] == 100,
          "a window found by its exe, and a region of it");

    r = g.actions.run("screenshot", {{"source", "boot"}});
    check(r.failure == Failure::NoBootScreen && r.error.contains("lsw-boot") &&
              r.error.contains("boot_display"),
          "a boot screenshot without the device: " + str(r.error));
    {
        const std::lock_guard lock{g.world.mutex};
        g.world.boot = QSize(1024, 768);
    }
    const int before = static_cast<int>(g.agent.requests().size());
    r = g.actions.run("screenshot", {{"source", "boot"}, {"max_width", 512}});
    QImage decoded;
    decoded.loadFromData(r.image ? r.image->data : QByteArray{}, "PNG");
    check(r.ok() && decoded.size() == QSize(512, 384) && r.detail["source"] == "boot" &&
              r.detail["source_width"] == 1024 &&
              static_cast<int>(g.agent.requests().size()) == before,
          "the boot screen through QEMU, scaled down, without the agent");
    bool dumped = false;
    for (const auto& command : g.qmp.commands()) {
        const auto arguments = command.value("arguments").toObject();
        dumped = dumped || (command.value("execute").toString() == "screendump" &&
                            arguments.value("device").toString() == "lsw-boot" &&
                            arguments.value("head").toInt() == 0);
    }
    check(dumped, "screendump names the boot device and its head");
    r = g.actions.run("screenshot",
                      {{"source", "boot"},
                       {"rect", {{"x", 1000}, {"y", 0}, {"width", 100}, {"height", 10}}},
                       {"format", "jpeg"}});
    decoded = QImage();
    decoded.loadFromData(r.image ? r.image->data : QByteArray{}, "JPEG");
    check(r.ok() && decoded.size() == QSize(24, 10) && r.image->mime_type() == "image/jpeg",
          "a region of the boot screen, as JPEG, cut to what there is");

    FakeQmp gone;
    gone.on([](const QJsonObject& command) {
        QmpChannel::Answer answer;
        if (command.value("execute").toString() == "screendump") {
            answer.error = QStringLiteral("Device 'lsw-boot' not found");
        }
        return answer;
    });
    Automation qemu_only(g.rpc, gone, g.files.path());
    r = Actions(qemu_only).run("screenshot", {{"source", "boot"}});
    check(r.failure == Failure::NoBootScreen, "QEMU's word for a missing device is understood");

    r = g.actions.run("find_windows", {{"title", "note"}});
    check(r.ok() && r.detail["count"] == 1 && r.detail["windows"][0]["hwnd"] == 0x101,
          "find_windows by title");
    r = g.actions.run("find_windows", {{"exe", "calc"}});
    check(r.failure == Failure::NotFound && r.error.contains("calc"), "nothing matches");
    r = g.actions.run("find_windows", json::object());
    check(r.ok() && r.detail["count"] == 2, "every window");

    r = g.actions.run("window_action", {{"window", {{"title", "notepad"}}}, {"command", "focus"}});
    check(r.ok() && g.last("window_command") == json({{"hwnd", 0x101}, {"command", "focus"}}) &&
              r.detail["foreground"] == 0x101 &&
              r.detail["window"]["title"] == "Untitled - Notepad",
          "focus");
    r = g.actions.run("window_action", {{"window", 0x101}, {"command", "move"}, {"width", 500}});
    check(r.ok() && g.last("window_command")["width"] == 500 &&
              !g.last("window_command").contains("x") && r.detail["width"] == 500,
          "move with only a width");
    r = g.actions.run("window_action", {{"window", {{"pid", 30}}}, {"command", "close"}});
    check(r.ok() && g.last("close_window") == json({{"hwnd", 0x202}}),
          "close a window of a process started by another");
    r = g.actions.run("window_action", {{"window", 0x999}, {"command", "close"}});
    check(r.failure == Failure::NotFound && r.error.contains("0x999"), "a window that is gone");

    Guest old;
    {
        const std::lock_guard lock{old.world.mutex};
        old.world.features = {};
    }
    r = old.actions.run("window_action", {{"window", 0x101}, {"command", "focus"}});
    check(r.failure == Failure::TooOld && r.error.contains("window_focus"),
          "focus on an old agent names window_focus");
    r = old.actions.run("screenshot", json::object());
    check(r.failure == Failure::TooOld && r.error.contains("screenshot") &&
              old.agent.count("screenshot") == 0,
          "a screenshot on an old agent says so without asking for one");
    r = old.actions.run("window_action", {{"window", 0x101}, {"command", "minimize"}});
    check(r.ok(), "minimize works with any agent");

    {
        const std::lock_guard lock{g.world.mutex};
        g.world.paint_from = g.world.lists + 2;
    }
    r = g.actions.run("wait_window", {{"title", "paint"}, {"timeout_ms", 5000}});
    check(r.ok() && r.detail["window"]["hwnd"] == 0x303 && r.detail["waited_ms"] > 0,
          "wait_window waits for a window to appear");
    r = g.actions.run("wait_window",
                      {{"title", "notepad"}, {"until", "disappears"}, {"timeout_ms", 250}});
    check(r.failure == Failure::Timeout && r.error.contains("within 250 ms"),
          "wait_window gives up: " + str(r.error));
    {
        const std::lock_guard lock{g.world.mutex};
        g.world.windows[0]["title"] = "*Untitled - Notepad";
    }
    r = g.actions.run("wait_window",
                      {{"window", 0x101}, {"until", "title_changes"}, {"timeout_ms", 250}});
    check(r.failure == Failure::Timeout && r.error.contains("did not change"),
          "a title that stays: " + str(r.error));
    r = g.actions.run("assert_window", {{"exe", "notepad"}, {"foreground", true}});
    check(r.ok(), "assert_window foreground");
    r = g.actions.run("assert_window", {{"title", "settings"}, {"minimized", false}});
    check(r.failure == Failure::Refused && r.error.contains("is minimized"),
          "assert_window says what differs: " + str(r.error));
    r = g.actions.run("assert_window", {{"title", "paint"}, {"exists", false}});
    check(r.failure == Failure::Refused, "assert_window exists false");

    r = g.actions.run("clipboard_get", json::object());
    check(r.ok() && r.detail["text"] == "copied" && r.detail["has_image"] == false,
          "clipboard_get");
    r = g.actions.run("launch", {{"app_id", "notepad"}});
    check(r.ok() && r.detail["pid"] == 77, "launch");
    r = g.actions.run("uia_invoke", {{"window", 0x101}, {"selector", "SaveButton"}});
    check(r.failure == Failure::Refused && r.error.contains("SaveButton"),
          "a UI Automation element that is not there is named: " + str(r.error));
    r = g.actions.run("display_layout", json::object());
    check(r.ok() && r.detail["tablet"]["width"] == 1920 && r.detail["input_desktop"] == "Default",
          "display_layout tells what the tablet spans");
}

void reach_tests() {
    World world;
    FakeQmp running;
    running.on([](const QJsonObject&) {
        QmpChannel::Answer answer;
        answer.state = QmpChannel::Answer::State::Done;
        return answer;
    });
    FakeQmp off;
    off.set_off(true);
    AgentRpcClient rpc;
    rpc.set_target(1, closed_port());
    QTemporaryDir files;
    Automation up(rpc, running, files.path());
    auto r = Actions(up).run("find_windows", json::object());
    check(r.failure == Failure::Unreachable && r.error.contains("key_press"),
          "an agent that does not answer, with what works without it: " + str(r.error));
    Automation down(rpc, off, files.path());
    r = Actions(down).run("find_windows", json::object());
    check(r.failure == Failure::Offline && r.error == "the VM is off", "the VM is off");

    FakeAgent ancient;
    ancient.on("system_info", [](const json&) { return json{{"os", "Windows 10"}}; });
    AgentRpcClient old_rpc;
    old_rpc.set_target(1, ancient.port());
    Automation old(old_rpc, running, files.path());
    r = Actions(old).run("clipboard_get", json::object());
    check(r.failure == Failure::TooOld && r.error.contains("clipboard_get") &&
              r.error.contains("Update the guest agent"),
          "an agent without the command is too old: " + str(r.error));
    r = Actions(old).run("display_layout", json::object());
    check(r.failure == Failure::TooOld && r.error.contains("display_layout"),
          "an agent without the feature is too old");
}

void macro_run_tests() {
    Guest g;
    QString why;
    const QString out = QDir(g.files.path()).filePath(QStringLiteral("run1"));
    auto macro =
        Macro::parse({{"output_dir", str(out)},
                      {"steps",
                       {{{"action", "find_windows"}, {"exe", "notepad"}, {"as", "editor"}},
                        {{"action", "window_action"}, {"window", "$editor"}, {"command", "focus"}},
                        {{"action", "find_windows"}, {"pid", "$editor.pid"}},
                        {{"action", "type_text"}, {"text", "$$5 off"}, {"via", "agent"}},
                        {{"action", "clipboard_get"}, {"as", "clip"}},
                        {{"action", "clipboard_set"}, {"text", "$clip.text"}},
                        {{"action", "screenshot"}},
                        {{"action", "wait"}, {"ms", 1}}}}},
                     &why);
    check(macro.has_value(), "the macro parses: " + str(why));
    if (!macro) {
        return;
    }
    MacroRunner runner(g.actions);
    int heard = 0;
    auto result = runner.run(*macro, [&](const MacroRunner::StepResult&) { ++heard; });
    check(result.ok() && result.steps.size() == 8 && heard == 8, "every step ran");
    check(g.last("window_command")["hwnd"] == 0x101, "$editor is the window it found");
    check(result.steps[2].detail["count"] == 1, "$editor.pid is its pid");
    check(g.last("type_text")["text"] == "$5 off", "$$ types a $");
    check(g.last("clipboard_set")["text"] == "copied", "a captured text");
    check(result.steps[6].screenshot == QDir(out).filePath("step-07-screenshot.png") &&
              QFile::exists(result.steps[6].screenshot),
          "a screenshot step saves into the output folder");
    const json body = result.to_json();
    check(body["ok"] == true && body["run"] == 8 && body["failed"] == 0 &&
              body["steps"][0]["index"] == 1 && body["steps"][0]["action"] == "find_windows" &&
              body["steps"][0].contains("ms") && body["steps"][6].contains("screenshot") &&
              body["output_dir"] == str(out),
          "the result lists each step");

    {
        const std::lock_guard lock{g.world.mutex};
        g.world.paint_from = g.world.lists + 1;
    }
    macro = Macro::parse(
        {{"steps",
          {{{"action", "assert_window"}, {"title", "paint"}, {"retries", 3}, {"retry_delay_ms", 0}},
           {{"action", "find_windows"}, {"title", "nothing"}, {"screenshot_on_error", true}},
           {{"action", "wait"}, {"ms", 1}},
           {{"action", "wait"}, {"ms", 1}}}}},
        &why);
    result = runner.run(*macro);
    check(result.steps.size() == 2 && result.steps[0].ok() && result.steps[0].attempts == 2,
          "a failed step is tried again");
    check(!result.ok() && result.skipped == 2 && result.failure() == Failure::NotFound &&
              result.steps[1].error.contains("nothing"),
          "the macro stops at a failure and counts what it skipped");
    check(!result.steps[1].screenshot.isEmpty() && QFile::exists(result.steps[1].screenshot) &&
              result.steps[1].screenshot.endsWith("step-02-error.png"),
          "a failed step's screenshot");

    macro = Macro::parse({{"stop_on_error", false},
                          {"steps",
                           {{{"action", "find_windows"},
                             {"title", "nothing"},
                             {"retries", 2},
                             {"retry_delay_ms", 0}},
                            {{"action", "wait"}, {"ms", 1}}}}},
                         &why);
    result = runner.run(*macro);
    check(result.steps.size() == 2 && !result.steps[0].ok() && result.steps[0].attempts == 3 &&
              result.steps[1].ok() && result.skipped == 0 && !result.ok(),
          "stop_on_error false goes on");

    macro = Macro::parse({{{"action", "find_windows"}, {"title", "notepad"}, {"as", "w"}},
                          {{"action", "find_windows"}, {"pid", "$w.nothing"}, {"retries", 5}}},
                         &why);
    result = runner.run(*macro);
    check(result.steps.size() == 2 && result.steps[1].failure == Failure::Invalid &&
              result.steps[1].attempts == 1 && result.steps[1].error.contains("no nothing"),
          "an invalid step is not retried: " + str(result.steps.back().error));

    macro = Macro::parse(
        {{{"action", "find_windows"}, {"title", "nothing"}, {"as", "w"}, {"stop_on_error", false}},
         {{"action", "window_action"}, {"window", "$w"}, {"command", "focus"}}},
        &why);
    result = runner.run(*macro);
    check(result.steps.size() == 2 && result.steps[1].error.contains("holds nothing"),
          "a capture of a failed step holds nothing");
}

json call(AutomationTool& tool, const json& args) {
    return tool.call(args);
}

void tool_tests() {
    const json image = ToolResult::image("{}", "QUJD", "image/png");
    check(image["content"].size() == 2 && image["content"][0]["type"] == "text" &&
              image["content"][1] ==
                  json({{"type", "image"}, {"data", "QUJD"}, {"mimeType", "image/png"}}) &&
              image.value("isError", false) == false,
          "an image tool result carries the text and the image");

    Guest g;
    auto tools = AutomationTool::all(g.actions);
    std::set<std::string> names;
    bool described = true;
    for (const auto& tool : tools) {
        names.insert(tool->name());
        described = described && !tool->description().empty() &&
                    tool->input_schema()["type"] == "object" && !tool->requires_agent();
    }
    check(names == std::set<std::string>{"screenshot", "display_layout", "find_windows",
                                         "window_action", "wait_window", "key_press", "type_text",
                                         "mouse", "run_macro"},
          "the automation tools");
    check(described, "each has a description and an object schema");
    const auto tool = [&](const std::string& name) -> AutomationTool& {
        for (auto& t : tools) {
            if (t->name() == name) {
                return *t;
            }
        }
        std::abort();
    };
    const auto body = [](const json& result) {
        return json::parse(result["content"][0]["text"].get<std::string>(), nullptr, false);
    };
    auto r = call(tool("screenshot"), json::object());
    QImage decoded;
    decoded.loadFromData(QByteArray::fromBase64(
                             QByteArray::fromStdString(r["content"][1]["data"].get<std::string>())),
                         "PNG");
    check(r.value("isError", false) == false && r["content"][1]["type"] == "image" &&
              r["content"][1]["mimeType"] == "image/png" && decoded.size() == QSize(4, 3) &&
              body(r)["width"] == 4,
          "the screenshot tool returns the image itself");
    r = call(tool("key_press"), {{"keys", "ctrl+hyper"}});
    check(r["isError"] == true && body(r)["failure"] == "invalid" &&
              body(r)["error"].get<std::string>().find("hyper") != std::string::npos,
          "a wrong key is an invalid call");
    r = call(tool("find_windows"), {{"title", "nothing"}});
    check(r["isError"] == true && body(r)["failure"] == "not_found", "not_found");
    r = call(
        tool("run_macro"),
        {{"steps", {{{"action", "key_press"}, {"keys", "a"}, {"hold_ms", 0}, {"delay_ms", 0}}}}});
    check(r.value("isError", false) == false && body(r)["steps"][0]["ok"] == true,
          "run_macro with steps");
    QTemporaryDir dir;
    const QString file = QDir(dir.path()).filePath("m.json");
    QFile out(file);
    (void)out.open(QIODevice::WriteOnly);
    out.write(R"([{"action": "wait", "ms": 1}, {"action": "fly"}])");
    out.close();
    r = call(tool("run_macro"), {{"file", str(file)}});
    check(r["isError"] == true && body(r)["failure"] == "invalid" &&
              body(r)["error"].get<std::string>().rfind("step 2", 0) == 0,
          "run_macro with a file is checked whole before it runs");
    check(g.agent.count("list_windows") == 1, "nothing ran of the invalid macro");
    const auto schema = tool("run_macro").input_schema();
    check(schema["properties"].contains("steps") && schema["properties"].contains("file"),
          "run_macro takes steps or a file");
}

class FakeGuest final : public GuestAccess {
public:
    explicit FakeGuest(Guest& guest) : guest_(guest) {}

    AgentRpcClient& rpc() override { return guest_.rpc; }

    QmpChannel& qmp() override { return guest_.qmp; }

    ExitCode ensure(bool, Output&, QString* why) override {
        ++ensures;
        if (off) {
            *why = QStringLiteral("Windows is off");
            return ExitCode::Offline;
        }
        return ExitCode::Done;
    }

    bool answers_now() override {
        ++asked;
        return !off;
    }

    int ensures = 0;
    int asked = 0;
    bool off = false;

private:
    Guest& guest_;
};

struct Ran {
    ExitCode code;
    QByteArray out;
    QString err;
};

QByteArray read_back(std::FILE* file) {
    std::fflush(file);
    std::rewind(file);
    QByteArray bytes;
    char buffer[4096];
    std::size_t n = 0;
    while ((n = std::fread(buffer, 1, sizeof(buffer), file)) > 0) {
        bytes.append(buffer, static_cast<qsizetype>(n));
    }
    std::fclose(file);
    return bytes;
}

Ran run(FakeGuest& guest, const QString& config, QStringList words) {
    words.prepend(QStringLiteral("auto"));
    words.prepend(QStringLiteral("lsw-manager"));
    std::FILE* out = std::tmpfile();
    std::FILE* err = std::tmpfile();
    auto line = CommandLine::standard();
    const ExitCode code = line.run(words, {guest,
                                           out,
                                           err,
                                           config,
                                           QStringLiteral("lsw"),
                                           QDir(config).filePath(QStringLiteral("cache")),
                                           {}});
    return {code, read_back(out), QString::fromUtf8(read_back(err))};
}

void cli_tests() {
    const auto line = CommandLine::standard();
    for (const auto& command :
         QStringList{"screenshot",
                     "screenshot --out a.png --title note --rect 0,0,10,10 --cursor",
                     "screenshot --boot --out - --max-width 640",
                     "layout",
                     "windows --exe notepad",
                     "window focus --title notepad",
                     "window move --window 0x101 --x 5 --width 100",
                     "wait-window --title paint --until disappears --timeout 500",
                     "key ctrl+shift+esc",
                     "key win+r --hold 50 --delay 10 --repeat 2",
                     "type hello world",
                     "type --via keys --char-delay 20 hi",
                     "click",
                     "click 10 20 --button right --count 2",
                     "mouse scroll --direction up --amount 3",
                     "mouse drag 1 2 3 4 --steps 5",
                     "click 5 5 --coordinates client --title notepad",
                     "run m.json",
                     "run m.json --continue --screenshot-on-error --output-dir d",
                     "actions",
                     "--json windows"}) {
        QStringList argv = {QStringLiteral("lsw-manager"), QStringLiteral("auto")};
        argv += command.split(QLatin1Char(' '));
        check(line.parse(argv).invocation.has_value(), "parses: auto " + str(command));
    }
    check(line.parse({"x", "auto", "run", "-"}).invocation.has_value(), "parses: auto run -");
    const auto negative = line.parse({"x", "auto", "mouse", "move", "--", "-100", "20"});
    check(negative.invocation && negative.invocation->args == QStringList({"move", "-100", "20"}),
          "negative coordinates after --");
    check(!line.parse({"x", "auto", "key"}).invocation, "key needs keys");
    check(!line.parse({"x", "auto", "window"}).invocation, "window needs a command");
    check(!line.parse({"x", "auto", "screenshot", "--bogus"}).invocation, "unknown options fail");
    check(!line.parse({"x", "auto"}).help.isEmpty(), "the area alone prints its help");

    Guest g;
    FakeGuest guest(g);
    QTemporaryDir config;
    auto r = run(guest, config.path(), {"key", "ctrl+c", "--hold", "0", "--delay", "0"});
    check(r.code == ExitCode::Done && guest.ensures == 0 &&
              g.qmp.events() == QStringList({"+ctrl +c", "-c -ctrl"}),
          "auto key goes to QEMU without starting Windows");
    r = run(guest, config.path(), {"key", "ctrl+hyper"});
    check(r.code == ExitCode::Usage && r.err.contains("hyper"), "auto key with a wrong key");
    r = run(guest, config.path(), {"windows", "--title", "note"});
    check(r.code == ExitCode::Done && guest.ensures == 1 && r.out.contains("Untitled - Notepad") &&
              !r.out.contains("Settings"),
          "auto windows --title");
    r = run(guest, config.path(), {"windows", "--exe", "calc"});
    check(r.code == ExitCode::NoMatch, "auto windows that match nothing exit 3");
    r = run(guest, config.path(), {"--json", "windows"});
    const json listed = json::parse(r.out.toStdString(), nullptr, false);
    check(r.code == ExitCode::Done && listed["count"] == 2, "auto windows --json");
    const QString shot = QDir(config.path()).filePath("shot.png");
    r = run(guest, config.path(), {"screenshot", "--out", shot});
    QImage read(shot);
    check(r.code == ExitCode::Done && read.size() == QSize(4, 3) && r.out.contains("Wrote"),
          "auto screenshot --out");
    r = run(guest, config.path(), {"screenshot", "--out", "-"});
    check(r.code == ExitCode::Done && r.out.startsWith("\x89PNG"), "auto screenshot to stdout");
    const int ensured = guest.ensures;
    r = run(guest, config.path(), {"screenshot", "--boot", "--out", shot});
    check(r.code == ExitCode::Offline && guest.ensures == ensured && r.err.contains("lsw-boot"),
          "auto screenshot --boot without a boot screen, without starting Windows");
    r = run(guest, config.path(), {"window", "focus", "--title", "notepad"});
    check(r.code == ExitCode::Done && g.last("window_command")["command"] == "focus",
          "auto window focus");
    r = run(guest, config.path(), {"window", "move", "--window", "0x101", "--x", "5"});
    check(r.code == ExitCode::Done && g.last("window_command")["x"] == 5 &&
              g.last("window_command")["hwnd"] == 0x101,
          "auto window move with a hex hwnd");
    r = run(guest, config.path(), {"window", "close"});
    check(r.code == ExitCode::Usage, "auto window without a window");
    g.qmp.clear();
    r = run(guest, config.path(), {"type", "--via", "keys", "--char-delay", "5", "ab"});
    check(r.code == ExitCode::Done && g.qmp.events().size() == 2, "auto type --via keys");
    const int asked = guest.asked;
    r = run(guest, config.path(), {"type", "hello"});
    check(r.code == ExitCode::Done && guest.asked == asked + 1 && guest.ensures == ensured + 2 &&
              g.last("type_text")["text"] == "hello" && r.out.contains("through the agent"),
          "auto type finds the agent without starting Windows");
    g.qmp.clear();
    r = run(guest, config.path(), {"mouse", "scroll", "--amount", "2"});
    check(r.code == ExitCode::Done && g.qmp.events().size() == 2, "auto mouse scroll");
    g.qmp.clear();
    r = run(guest, config.path(), {"click", "10", "20", "--hold", "0"});
    check(r.code == ExitCode::Done && g.qmp.events().size() == 3 && r.out.contains("pointer is at"),
          "auto click");
    r = run(guest, config.path(), {"click", "10"});
    check(r.code == ExitCode::Usage, "auto click with one coordinate");
    r = run(guest, config.path(), {"wait-window", "--title", "notepad", "--timeout", "500"});
    check(r.code == ExitCode::Done, "auto wait-window");

    const QString macro = QDir(config.path()).filePath("m.json");
    QFile file(macro);
    (void)file.open(QIODevice::WriteOnly);
    file.write(R"([{"action": "key_press", "keys": "a", "hold_ms": 0, "delay_ms": 0},
                   {"action": "find_windows", "title": "nothing"},
                   {"action": "wait", "ms": 1}])");
    file.close();
    r = run(guest, config.path(), {"run", macro});
    check(r.code == ExitCode::NoMatch && r.out.contains("FAIL 2 find_windows") &&
              r.out.contains("1 skipped"),
          "auto run stops at a failure: " + r.out.toStdString());
    r = run(guest, config.path(), {"run", macro, "--continue"});
    check(r.code == ExitCode::NoMatch && r.out.contains("0 skipped"), "auto run --continue");
    (void)file.open(QIODevice::WriteOnly | QIODevice::Truncate);
    file.write(R"([{"action": "key_press", "keys": "a", "hold": 0}])");
    file.close();
    r = run(guest, config.path(), {"run", macro});
    check(r.code == ExitCode::Usage && r.err.contains("step 1 (key_press)"),
          "auto run checks the macro first");
    r = run(guest, config.path(), {"actions"});
    check(r.code == ExitCode::Done && r.out.contains("uia_tree_dump") && r.out.contains("as:"),
          "auto actions");

    guest.off = true;
    r = run(guest, config.path(), {"windows"});
    check(r.code == ExitCode::Offline && r.err.contains("Windows is off"),
          "auto windows with Windows off");
}

}  // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QTemporaryDir settings;
    qputenv("XDG_CONFIG_HOME", settings.path().toLocal8Bit());
    qputenv("XDG_RUNTIME_DIR", settings.path().toLocal8Bit());
    key_names_tests();
    us_keyboard_tests();
    tablet_mapping_tests();
    model_tests();
    action_specs_tests();
    macro_parse_tests();
    input_tests();
    typing_tests();
    screenshot_and_window_tests();
    reach_tests();
    macro_run_tests();
    tool_tests();
    cli_tests();
    std::printf("%s\n", g_failures == 0 ? "PASS" : "FAILED");
    return g_failures == 0 ? 0 : 1;
}
