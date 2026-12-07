#include "lsw/host/services/automation/action_specs.hpp"

#include "lsw/host/services/automation/key_names.hpp"
#include "lsw/host/services/automation/window_query.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>

namespace lsw::host::services::automation {

namespace {

using nlohmann::json;
using Kind = ActionSpecs::Kind;
using Field = ActionSpecs::Field;
using Spec = ActionSpecs::Spec;

constexpr std::int64_t kLongestWaitMs = 600000;

Field field(const char* name, Kind kind, const char* help) {
    return {QString::fromLatin1(name), kind, QString::fromUtf8(help), false, {}, {}, {}};
}

Field required(Field f) {
    f.required = true;
    return f;
}

Field among(Field f, const char* choices) {
    f.choices = QString::fromLatin1(choices).split(QLatin1Char(' '));
    return f;
}

Field within(Field f, std::int64_t least, std::int64_t most) {
    f.least = least;
    f.most = most;
    return f;
}

QVector<Field> query_fields() {
    return {
        field("title", Kind::String, "Part of the window's title, in any case."),
        field("title_regex", Kind::String,
              "A regular expression searched in the title (Perl syntax; (?i) for any case)."),
        field("exe", Kind::String,
              "The window's executable: its file name, with or without .exe, in any case, or "
              "part of its path when it has a slash or backslash."),
        within(field("pid", Kind::Integer,
                     "The window's process id, or the id of the process that launched it."),
               1, 0xffffffff),
    };
}

Field window_field(const char* help) {
    return field("window", Kind::Window, help);
}

QVector<Spec> make_specs() {
    QVector<Spec> specs;
    const auto add = [&specs](const char* name, const char* summary, QVector<Field> fields) {
        specs.push_back({QString::fromLatin1(name), QString::fromUtf8(summary), std::move(fields)});
    };

    add("screenshot",
        "Captures the guest's desktop, one window or a region of either through the agent, or "
        "the VM's boot screen through QEMU (source boot: the firmware, the boot manager and "
        "Windows until its display driver starts; once Windows runs it keeps its last picture). "
        "Answers with the image and where it lies: x, y, source_width and source_height in "
        "desktop pixels (boot screen pixels for the boot screen), so a point of the image is "
        "desktop x + image_x * source_width / width.",
        {among(field("source", Kind::String,
                     "desktop (the default): through the agent, which needs an updated agent; "
                     "boot: the boot screen, through QEMU."),
               "desktop boot"),
         window_field("Capture this window only (desktop source)."),
         field("rect", Kind::Rect,
               "Capture this region: desktop pixels, the window's own pixels from its top-left "
               "when window is given, or boot screen pixels."),
         field("occluded", Kind::Boolean,
               "With window: draw the window itself (PrintWindow) even where other windows "
               "cover it."),
         field("cursor", Kind::Boolean, "Draw the pointer (desktop source)."),
         within(field("max_width", Kind::Integer, "Scale the image down to this width at most."), 1,
                16384),
         within(field("max_height", Kind::Integer, "Scale the image down to this height at most."),
                1, 16384),
         among(field("format", Kind::String, "png (the default) or jpeg."), "png jpeg"),
         within(field("quality", Kind::Integer, "JPEG quality, 1 to 100."), 1, 100),
         field("save", Kind::String, "Also write the image to this file on the host.")});

    add("display_layout",
        "Windows' virtual desktop and its monitors in desktop pixels, where the pointer is, and "
        "which desktop takes input: Default, or Winlogon while UAC or the lock screen is up. "
        "tablet is the area mouse coordinates are spread over. Needs an updated agent.",
        {});

    add("find_windows",
        "Lists the guest's visible top-level windows that match every condition given, topmost "
        "first: hwnd, pid, title, exe_path and their frame in desktop pixels (x, y, width, "
        "height; client_x, client_y, minimized, maximized and foreground from an updated "
        "agent). Without conditions it lists all of them; with conditions and no match it fails "
        "with not_found.",
        query_fields());

    add("window_action",
        "Acts on one window: focus (restores it and brings it to the foreground), move (its "
        "frame to x, y and/or to width, height in desktop pixels; restores it first), minimize, "
        "maximize, restore, or close (asks it to close, as its close button does). focus and "
        "move need an updated agent.",
        {required(window_field("The window to act on.")),
         required(among(field("command", Kind::String, "What to do."),
                        "focus move minimize maximize restore close")),
         field("x", Kind::Integer, "move: the frame's new left edge."),
         field("y", Kind::Integer, "move: the frame's new top edge."),
         within(field("width", Kind::Integer, "move: the frame's new width."), 1, 65535),
         within(field("height", Kind::Integer, "move: the frame's new height."), 1, 65535)});

    {
        QVector<Field> fields = query_fields();
        fields << window_field("This window: appears waits for it to match the conditions, "
                               "disappears for it to close or stop matching, title_changes "
                               "watches its title.")
               << among(field("until", Kind::String,
                              "appears (the default): until a window matches; disappears: until "
                              "none does; title_changes: until the title of the window (or of "
                              "the first match at the start) differs from what it was."),
                        "appears disappears title_changes")
               << within(field("timeout_ms", Kind::Integer,
                               "How long to wait: 10000 by default, at most 600000."),
                         0, kLongestWaitMs);
        add("wait_window",
            "Waits for a window to appear, to disappear, or for its title to change, polling "
            "the windows five times a second. Fails with timeout when it does not happen in "
            "time.",
            std::move(fields));
    }

    {
        QVector<Field> fields = query_fields();
        fields << window_field("This window.")
               << field("exists", Kind::Boolean,
                        "true (the default): a window matches; false: none does.")
               << field("foreground", Kind::Boolean,
                        "The match is (true) or is not (false) the foreground window; needs an "
                        "updated agent.")
               << field("minimized", Kind::Boolean, "The match is or is not minimized.")
               << field("maximized", Kind::Boolean, "The match is or is not maximized.");
        add("assert_window",
            "Checks, without waiting, that a window matching the conditions exists (or with "
            "exists false that none does) and, if asked, its state. Fails with not_found or "
            "refused naming what differs.",
            std::move(fields));
    }

    add("key_press",
        "Presses keys through the VM's virtual keyboard, so they reach whatever the guest "
        "shows: the boot screen, the login screen and UAC's secure desktop too. A chord joins "
        "keys with + (ctrl+shift+esc, win+r, alt+f4, ctrl+alt+delete), pressed in order and "
        "released in reverse; several chords, in a list or separated by spaces (\"ctrl+a "
        "delete\"), are pressed one after the other. Keys are physical keys of a US keyboard: "
        "letters, digits, f1-f24, enter, esc, tab, space, backspace, delete, insert, home, end, "
        "pageup, pagedown, up, down, left, right, shift, ctrl, alt, win (rshift, rctrl, ralt or "
        "altgr, rwin), menu, capslock, numlock, scrolllock, printscreen, pause, numpad0-numpad9, "
        "numpadenter, plus (the numpad's +), - = [ ] ; ' ` \\ , . /, volumeup, volumedown, mute, "
        "playpause, nexttrack, prevtrack, browserback, and every QEMU qcode.",
        {required(field("keys", Kind::Keys, "The chords: a text or a list of texts.")),
         within(field("hold_ms", Kind::Integer, "How long each chord is held: 40 ms by default."),
                0, 60000),
         within(field("delay_ms", Kind::Integer, "The pause after each chord: 40 ms by default."),
                0, 60000),
         within(field("repeat", Kind::Integer, "Press the whole sequence this many times."), 1,
                1000)});

    add("type_text",
        "Types text. Through the agent it is Unicode input, any character, and needs an updated "
        "agent; with the virtual keyboard (via keys) it is what a US keyboard types, which "
        "needs the guest's layout to be US English and caps lock off, and other characters are "
        "skipped and listed. via auto (the default) types through the agent and falls back to "
        "keys when the agent cannot: it has no type_text, it does not answer, or it refused "
        "(input goes to the login screen or UAC's secure desktop).",
        {required(field("text", Kind::String, "The text; \\n is enter and \\t tab.")),
         among(field("via", Kind::String, "auto, agent or keys."), "auto agent keys"),
         within(field("char_delay_ms", Kind::Integer,
                      "The pause after each character: 0 ms through the agent and 15 ms with "
                      "keys by default; at least 5 ms with keys, which QEMU's keyboard needs."),
                0, 10000)});

    add("mouse",
        "Moves the pointer, clicks, drags and scrolls through the VM's virtual tablet. command: "
        "move (to x, y), click (count clicks, at x, y if given, else where the pointer is), "
        "down or up (presses or releases a button), drag (presses at x, y, moves to to_x, to_y "
        "in steps, releases), scroll (amount notches in direction, at x, y if given; left and "
        "right are shift and the wheel, which Windows applications scroll sideways with). "
        "coordinates: desktop pixels (the default; needs an updated agent), window (from the "
        "window's top-left), client (from its client area's), boot (boot screen pixels) or "
        "tablet (QEMU's 0..32767 axes over whatever the guest maps them to). With desktop, "
        "window or client coordinates and an updated agent, cursor is where Windows put the "
        "pointer, and warning says so when that is not where it was sent.",
        {required(among(field("command", Kind::String, "What to do."),
                        "move click down up drag scroll")),
         field("x", Kind::Integer, "Where: the horizontal coordinate."),
         field("y", Kind::Integer, "Where: the vertical coordinate."),
         field("to_x", Kind::Integer, "drag: where to release, horizontally."),
         field("to_y", Kind::Integer, "drag: where to release, vertically."),
         among(field("coordinates", Kind::String,
                     "desktop (the default), window, client, boot or tablet."),
               "desktop window client boot tablet"),
         window_field("The window that window and client coordinates start from."),
         among(field("button", Kind::String, "left (the default), right, middle, side or extra."),
               "left right middle side extra"),
         within(field("count", Kind::Integer, "click: 2 is a double click, 3 a triple click."), 1,
                10),
         among(field("direction", Kind::String, "scroll: up, down (the default), left or right."),
               "up down left right"),
         within(field("amount", Kind::Integer, "scroll: wheel notches, 1 by default."), 1, 100),
         within(field("steps", Kind::Integer, "drag: moves between its ends, 10 by default."), 1,
                1000),
         within(field("hold_ms", Kind::Integer,
                      "How long a click holds the button (40 ms by default), or a drag waits "
                      "after pressing and before releasing (100 ms)."),
                0, 60000),
         field("modifiers", Kind::Keys, "Keys held during the command: ctrl, shift+alt...")});

    add("launch",
        "Starts a program in the user's session, as the launch tool does. detail has its pid.",
        {required(field("app_id", Kind::String, "An absolute path to an .exe or .lnk.")),
         field("args", Kind::String, "The command line arguments."),
         within(field("session", Kind::Integer, "A Windows session other than the console's."), 0,
                65535)});

    add("wait", "Pauses.",
        {required(
            within(field("ms", Kind::Integer, "How long, at most 600000."), 0, kLongestWaitMs))});

    add("clipboard_get", "Reads the guest's clipboard: text, and whether it holds an image.", {});

    add("clipboard_set", "Puts text on the guest's clipboard.",
        {required(field("text", Kind::String, "The text."))});

    const Field selector = required(
        field("selector", Kind::String,
              "A UI Automation element of the window: its AutomationId, or else its Name, exactly "
              "(uia_tree_dump lists them)."));
    add("uia_invoke", "Invokes (clicks) a UI Automation element of a window.",
        {required(window_field("The window.")), selector});
    add("uia_set_value", "Sets the value of a UI Automation element (a text box) of a window.",
        {required(window_field("The window.")), selector,
         required(field("value", Kind::String, "The new value."))});
    add("uia_get_text", "Reads the text of a window through UI Automation.",
        {required(window_field("The window.")),
         within(field("max_chars", Kind::Integer, "At most this many characters (32768)."), 1,
                1 << 24)});
    add("uia_tree_dump", "Lists a window's UI Automation elements.",
        {required(window_field("The window.")),
         within(field("max_depth", Kind::Integer, "How deep, 4 by default."), 1, 64)});
    return specs;
}

QString kind_word(Kind kind) {
    switch (kind) {
    case Kind::Integer:
        return QStringLiteral("integer");
    case Kind::Boolean:
        return QStringLiteral("true or false");
    case Kind::String:
        return QStringLiteral("text");
    case Kind::Window:
        return QStringLiteral("window: an hwnd or {title, title_regex, exe, pid}");
    case Kind::Keys:
        return QStringLiteral("keys");
    case Kind::Rect:
        return QStringLiteral("{x, y, width, height}");
    }
    return {};
}

bool integral(const json& value) {
    return value.is_number_integer() ||
           (value.is_number_float() &&
            value.get<double>() ==
                static_cast<double>(static_cast<std::int64_t>(value.get<double>())));
}

std::int64_t integer_of(const json& value) {
    return value.is_number_integer() ? value.get<std::int64_t>()
                                     : static_cast<std::int64_t>(value.get<double>());
}

QString check_rect(const json& value) {
    if (!value.is_object()) {
        return QStringLiteral("is {x, y, width, height}");
    }
    for (const auto& [key, entry] : value.items()) {
        if (key != "x" && key != "y" && key != "width" && key != "height") {
            return QStringLiteral("has no %1: it is {x, y, width, height}")
                .arg(QString::fromStdString(key));
        }
        if (!integral(entry)) {
            return QStringLiteral("%1 is an integer").arg(QString::fromStdString(key));
        }
    }
    for (const char* key : {"x", "y", "width", "height"}) {
        if (!value.contains(key)) {
            return QStringLiteral("needs %1").arg(QLatin1String(key));
        }
    }
    if (integer_of(value["width"]) <= 0 || integer_of(value["height"]) <= 0) {
        return QStringLiteral("needs a width and a height above 0");
    }
    return {};
}

QStringList key_entries(const json& value) {
    QStringList entries;
    if (value.is_string()) {
        entries << QString::fromStdString(value.get<std::string>());
    } else if (value.is_array()) {
        for (const auto& entry : value) {
            if (entry.is_string()) {
                entries << QString::fromStdString(entry.get<std::string>());
            }
        }
    }
    return entries;
}

// value with "$$" texts unescaped and each capture reference replaced by a value of the kind it
// stands in for, which it can only be checked as when the macro runs; unknown gets the first
// reference to no capture.
json stand_in(const json& value, Kind kind, const std::string& key, const QSet<QString>& captures,
              QString* unknown) {
    if (value.is_object()) {
        json out = json::object();
        for (const auto& [name, entry] : value.items()) {
            const bool number = name == "pid" || name == "hwnd" || name == "x" || name == "y" ||
                                name == "width" || name == "height";
            out[name] =
                stand_in(entry, number ? Kind::Integer : Kind::String, name, captures, unknown);
        }
        return out;
    }
    if (value.is_array()) {
        json out = json::array();
        for (const auto& entry : value) {
            out.push_back(stand_in(entry, kind, key, captures, unknown));
        }
        return out;
    }
    if (!value.is_string()) {
        return value;
    }
    const std::string& text = value.get_ref<const std::string&>();
    if (text.rfind("$$", 0) == 0) {
        return text.substr(1);
    }
    const QString capture = ActionSpecs::capture_of(value);
    if (capture.isEmpty()) {
        return value;
    }
    if (!captures.contains(capture) && unknown->isEmpty()) {
        *unknown = capture;
    }
    switch (kind) {
    case Kind::Integer:
    case Kind::Window:
        return 1;
    case Kind::Boolean:
        return true;
    case Kind::Rect:
        return {{"x", 0}, {"y", 0}, {"width", 1}, {"height", 1}};
    case Kind::Keys:
        return "a";
    case Kind::String:
        break;
    }
    return "a";
}

// Why value does not suit the field; empty when it does.
QString check(const Field& f, const json& value) {
    switch (f.kind) {
    case Kind::Integer: {
        if (!integral(value)) {
            return QStringLiteral("is an integer");
        }
        const std::int64_t number = integer_of(value);
        if (f.least && number < *f.least) {
            return QStringLiteral("is at least %1").arg(*f.least);
        }
        if (f.most && number > *f.most) {
            return QStringLiteral("is at most %1").arg(*f.most);
        }
        return {};
    }
    case Kind::Boolean:
        return value.is_boolean() ? QString{} : QStringLiteral("is true or false");
    case Kind::String: {
        if (!value.is_string()) {
            return QStringLiteral("is a text");
        }
        const QString text = QString::fromStdString(value.get<std::string>());
        if (!f.choices.isEmpty() && !f.choices.contains(text)) {
            return QStringLiteral("is one of %1, not %2")
                .arg(f.choices.join(QStringLiteral(", ")), text);
        }
        return {};
    }
    case Kind::Window: {
        if (integral(value)) {
            return integer_of(value) > 0 ? QString{} : QStringLiteral("is an hwnd above 0");
        }
        if (!value.is_object()) {
            return QStringLiteral("is an hwnd or {title, title_regex, exe, pid}");
        }
        QString why;
        const auto query = WindowQuery::from_json(value, &why);
        if (!query) {
            return why;
        }
        return query->empty() ? QStringLiteral("names no window: give title, title_regex, exe "
                                               "or pid")
                              : QString{};
    }
    case Kind::Keys: {
        if (!value.is_string() && !value.is_array()) {
            return QStringLiteral("is keys: a text such as ctrl+c, or a list of them");
        }
        if (value.is_array()) {
            for (const auto& entry : value) {
                if (!entry.is_string()) {
                    return QStringLiteral("is a list of texts");
                }
            }
        }
        QString why;
        return KeyNames::sequence(key_entries(value), &why) ? QString{} : why;
    }
    case Kind::Rect:
        return check_rect(value);
    }
    return {};
}

bool has(const json& args, const char* key) {
    return args.is_object() && args.contains(key);
}

QString text(const json& args, const char* key, const char* fallback) {
    const auto it = args.find(key);
    return it != args.end() && it->is_string() ? QString::fromStdString(it->get<std::string>())
                                               : QString::fromLatin1(fallback);
}

bool has_query(const json& args) {
    for (const auto& key : {"title", "title_regex", "exe", "pid"}) {
        if (has(args, key)) {
            return true;
        }
    }
    return false;
}

// What one field alone cannot say: the fields a command needs together.
QString check_together(const QString& action, const json& args) {
    if (action == QLatin1String("mouse")) {
        const QString command = text(args, "command", "");
        const QString coordinates = text(args, "coordinates", "desktop");
        if (has(args, "x") != has(args, "y")) {
            return QStringLiteral("x and y go together");
        }
        if (has(args, "to_x") != has(args, "to_y")) {
            return QStringLiteral("to_x and to_y go together");
        }
        if ((command == QLatin1String("move") || command == QLatin1String("drag")) &&
            !has(args, "x")) {
            return QStringLiteral("%1 needs x and y").arg(command);
        }
        if (command == QLatin1String("drag") && !has(args, "to_x")) {
            return QStringLiteral("drag needs to_x and to_y");
        }
        if (command != QLatin1String("drag") && has(args, "to_x")) {
            return QStringLiteral("to_x and to_y are for drag");
        }
        if ((coordinates == QLatin1String("window") || coordinates == QLatin1String("client")) &&
            !has(args, "window")) {
            return QStringLiteral("%1 coordinates need window").arg(coordinates);
        }
        if (has(args, "window") && coordinates != QLatin1String("window") &&
            coordinates != QLatin1String("client")) {
            return QStringLiteral("window goes with coordinates window or client");
        }
        if (has(args, "direction") && command != QLatin1String("scroll")) {
            return QStringLiteral("direction is for scroll");
        }
        if (has(args, "count") && command != QLatin1String("click")) {
            return QStringLiteral("count is for click");
        }
        return {};
    }
    if (action == QLatin1String("window_action")) {
        const bool any =
            has(args, "x") || has(args, "y") || has(args, "width") || has(args, "height");
        if (text(args, "command", "") == QLatin1String("move")) {
            return any ? QString{} : QStringLiteral("move needs x, y, width or height");
        }
        return any ? QStringLiteral("x, y, width and height are for move") : QString{};
    }
    if (action == QLatin1String("wait_window")) {
        const QString until = text(args, "until", "appears");
        if (until == QLatin1String("appears") && !has_query(args)) {
            return QStringLiteral("appears needs title, title_regex, exe or pid");
        }
        if (!has_query(args) && !has(args, "window")) {
            return QStringLiteral("%1 needs window, title, title_regex, exe or pid").arg(until);
        }
        return {};
    }
    if (action == QLatin1String("assert_window")) {
        return has_query(args) || has(args, "window")
                   ? QString{}
                   : QStringLiteral("needs window, title, title_regex, exe or pid");
    }
    if (action == QLatin1String("screenshot") &&
        text(args, "source", "desktop") == QLatin1String("boot")) {
        for (const char* key : {"window", "occluded", "cursor"}) {
            if (has(args, key)) {
                return QStringLiteral("%1 is not for the boot screen").arg(QLatin1String(key));
            }
        }
    }
    if (action == QLatin1String("screenshot") && has(args, "occluded") && !has(args, "window")) {
        return QStringLiteral("occluded goes with window");
    }
    return {};
}

}  // namespace

const QVector<Spec>& ActionSpecs::all() {
    static const QVector<Spec> specs = make_specs();
    return specs;
}

const Spec* ActionSpecs::find(const QString& action) {
    for (const auto& spec : all()) {
        if (spec.name == action) {
            return &spec;
        }
    }
    return nullptr;
}

QString ActionSpecs::capture_of(const json& value) {
    if (!value.is_string()) {
        return {};
    }
    const QString text = QString::fromStdString(value.get<std::string>());
    if (!text.startsWith(QLatin1Char('$')) || text.startsWith(QLatin1String("$$"))) {
        return {};
    }
    return text.mid(1).section(QLatin1Char('.'), 0, 0);
}

QString ActionSpecs::validate(const QString& action, const json& args) {
    const Spec* spec = find(action);
    if (spec == nullptr) {
        QStringList names;
        for (const auto& known : all()) {
            names << known.name;
        }
        return QStringLiteral("no action is named %1 (they are %2)")
            .arg(action, names.join(QStringLiteral(", ")));
    }
    if (!args.is_object()) {
        return QStringLiteral("%1 takes an object of fields").arg(action);
    }
    QStringList known;
    for (const auto& f : spec->fields) {
        known << f.name;
    }
    for (const auto& [key, value] : args.items()) {
        const QString name = QString::fromStdString(key);
        const auto f = std::find_if(spec->fields.begin(), spec->fields.end(),
                                    [&](const Field& candidate) { return candidate.name == name; });
        if (f == spec->fields.end()) {
            return known.isEmpty() ? QStringLiteral("%1 takes no field %2").arg(action, name)
                                   : QStringLiteral("%1 has no field %2 (it takes %3)")
                                         .arg(action, name, known.join(QStringLiteral(", ")));
        }
        if (const QString why = check(*f, value); !why.isEmpty()) {
            return QStringLiteral("%1 %2").arg(name, why);
        }
    }
    for (const auto& f : spec->fields) {
        if (f.required && !args.contains(f.name.toStdString())) {
            return QStringLiteral("%1 needs %2").arg(action, f.name);
        }
    }
    if (const QString why = check_together(action, args); !why.isEmpty()) {
        return QStringLiteral("%1: %2").arg(action, why);
    }
    return {};
}

QString ActionSpecs::validate_step(const QString& action, const json& args,
                                   const QSet<QString>& captures) {
    const Spec* spec = find(action);
    if (spec == nullptr || !args.is_object()) {
        return validate(action, args);
    }
    QString unknown;
    json literal = json::object();
    for (const auto& [key, value] : args.items()) {
        const auto f = std::find_if(spec->fields.begin(), spec->fields.end(), [&](const Field& c) {
            return c.name == QString::fromStdString(key);
        });
        literal[key] =
            f == spec->fields.end() ? value : stand_in(value, f->kind, key, captures, &unknown);
        if (!unknown.isEmpty()) {
            return QStringLiteral("%1: $%2 names no capture of an earlier step (\"as\": \"%2\"); "
                                  "a text that starts with $ is written $$")
                .arg(QString::fromStdString(key), unknown);
        }
    }
    return validate(action, literal);
}

bool ActionSpecs::needs_agent(const QString& action, const json& args) {
    if (action == QLatin1String("key_press") || action == QLatin1String("wait")) {
        return false;
    }
    if (action == QLatin1String("screenshot")) {
        return text(args, "source", "desktop") != QLatin1String("boot");
    }
    if (action == QLatin1String("mouse")) {
        const QString coordinates = text(args, "coordinates", "desktop");
        return coordinates != QLatin1String("boot") && coordinates != QLatin1String("tablet");
    }
    if (action == QLatin1String("type_text")) {
        return text(args, "via", "auto") == QLatin1String("agent");
    }
    return true;
}

json ActionSpecs::schema(const Spec& spec) {
    json properties = json::object();
    json needed = json::array();
    for (const auto& f : spec.fields) {
        json entry;
        switch (f.kind) {
        case Kind::Integer:
            entry = {{"type", "integer"}};
            if (f.least) {
                entry["minimum"] = *f.least;
            }
            if (f.most) {
                entry["maximum"] = *f.most;
            }
            break;
        case Kind::Boolean:
            entry = {{"type", "boolean"}};
            break;
        case Kind::String:
            entry = {{"type", "string"}};
            if (!f.choices.isEmpty()) {
                json choices = json::array();
                for (const auto& choice : f.choices) {
                    choices.push_back(choice.toStdString());
                }
                entry["enum"] = std::move(choices);
            }
            break;
        case Kind::Window: {
            json query = json::object();
            for (const auto& q : query_fields()) {
                query[q.name.toStdString()] = {
                    {"type", q.kind == Kind::Integer ? "integer" : "string"},
                    {"description", q.help.toStdString()}};
            }
            query["hwnd"] = {{"type", "integer"}, {"description", "The window's handle."}};
            entry = {
                {"anyOf",
                 json::array({{{"type", "integer"},
                               {"description", "The window's hwnd (find_windows lists them)."}},
                              {{"type", "object"},
                               {"properties", std::move(query)},
                               {"additionalProperties", false},
                               {"description", "The topmost window matching all of these."}}})}};
            break;
        }
        case Kind::Keys:
            entry = {
                {"anyOf", json::array({{{"type", "string"}},
                                       {{"type", "array"}, {"items", {{"type", "string"}}}}})}};
            break;
        case Kind::Rect:
            entry = {{"type", "object"},
                     {"properties",
                      {{"x", {{"type", "integer"}}},
                       {"y", {{"type", "integer"}}},
                       {"width", {{"type", "integer"}, {"minimum", 1}}},
                       {"height", {{"type", "integer"}, {"minimum", 1}}}}},
                     {"required", {"x", "y", "width", "height"}},
                     {"additionalProperties", false}};
            break;
        }
        entry["description"] = f.help.toStdString();
        properties[f.name.toStdString()] = std::move(entry);
        if (f.required) {
            needed.push_back(f.name.toStdString());
        }
    }
    json out = {
        {"type", "object"}, {"properties", std::move(properties)}, {"additionalProperties", false}};
    if (!needed.empty()) {
        out["required"] = std::move(needed);
    }
    return out;
}

QString ActionSpecs::reference() {
    QString out;
    for (const auto& spec : all()) {
        out += QStringLiteral("%1: %2\n").arg(spec.name, spec.summary);
        for (const auto& f : spec.fields) {
            const QString kind =
                f.choices.isEmpty() ? kind_word(f.kind) : f.choices.join(QLatin1Char('|'));
            out += QStringLiteral("  %1 (%2%3): %4\n")
                       .arg(f.name, kind, f.required ? QStringLiteral(", required") : QString{},
                            f.help);
        }
    }
    return out;
}

}  // namespace lsw::host::services::automation
