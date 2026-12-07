#include "lsw/host/services/automation/key_names.hpp"

#include <QHash>
#include <utility>
#include <vector>

namespace lsw::host::services::automation {

namespace {

struct Alias {
    const char* qcode;
    std::vector<const char*> names;
};

// Names that mean a key whose qcode reads differently. menu is the context menu key (QEMU calls
// it compose; QEMU's own menu is a key Windows ignores), plus the numpad's +, as no key types +
// without shift.
const std::vector<Alias>& alias_table() {
    static const std::vector<Alias> table{
        {"meta_l",
         {"win", "windows", "lwin", "leftwin", "winleft", "super", "lsuper", "meta", "lmeta", "cmd",
          "command", "start"}},
        {"meta_r", {"rwin", "rightwin", "winright", "rsuper", "rmeta"}},
        {"ctrl", {"control", "lctrl", "leftctrl", "ctrlleft", "lcontrol", "ctrll"}},
        {"ctrl_r", {"rctrl", "rightctrl", "ctrlright", "rcontrol"}},
        {"alt", {"lalt", "leftalt", "altleft", "option"}},
        {"alt_r", {"ralt", "rightalt", "altright", "altgr"}},
        {"shift", {"lshift", "leftshift", "shiftleft"}},
        {"shift_r", {"rshift", "rightshift", "shiftright"}},
        {"ret", {"enter", "return"}},
        {"esc", {"escape"}},
        {"spc", {"space", "spacebar"}},
        {"backspace", {"bksp", "bs"}},
        {"delete", {"del"}},
        {"insert", {"ins"}},
        {"pgup", {"pageup", "prior"}},
        {"pgdn", {"pagedown", "pgdown", "next"}},
        {"up", {"arrowup", "uparrow"}},
        {"down", {"arrowdown", "downarrow"}},
        {"left", {"arrowleft", "leftarrow"}},
        {"right", {"arrowright", "rightarrow"}},
        {"compose", {"menu", "apps", "application", "contextmenu"}},
        {"caps_lock", {"capslock", "caps"}},
        {"num_lock", {"numlock"}},
        {"scroll_lock", {"scrolllock", "scroll"}},
        {"print", {"printscreen", "prtsc", "prtscn", "prtscr", "prntscrn", "snapshot"}},
        {"pause", {"break"}},
        {"minus", {"hyphen", "dash"}},
        {"equal", {"equals"}},
        {"bracket_left", {"leftbracket", "lbracket", "bracketleft"}},
        {"bracket_right", {"rightbracket", "rbracket", "bracketright"}},
        {"apostrophe", {"quote", "singlequote"}},
        {"grave_accent", {"grave", "backtick", "backquote"}},
        {"dot", {"period", "fullstop"}},
        {"less", {"oem102", "intlbackslash"}},
        {"kp_0", {"numpad0", "num0"}},
        {"kp_1", {"numpad1", "num1"}},
        {"kp_2", {"numpad2", "num2"}},
        {"kp_3", {"numpad3", "num3"}},
        {"kp_4", {"numpad4", "num4"}},
        {"kp_5", {"numpad5", "num5"}},
        {"kp_6", {"numpad6", "num6"}},
        {"kp_7", {"numpad7", "num7"}},
        {"kp_8", {"numpad8", "num8"}},
        {"kp_9", {"numpad9", "num9"}},
        {"kp_add", {"numpadadd", "numpadplus", "plus", "add"}},
        {"kp_subtract", {"numpadsubtract", "numpadminus", "subtract"}},
        {"kp_multiply", {"numpadmultiply", "multiply"}},
        {"kp_divide", {"numpaddivide", "divide"}},
        {"kp_decimal", {"numpaddecimal", "numpaddot", "decimal"}},
        {"kp_enter", {"numpadenter"}},
        {"kp_equals", {"numpadequals", "numpadequal"}},
        {"kp_comma", {"numpadcomma"}},
        {"audiomute", {"mute", "volumemute"}},
        {"volumeup", {"volup"}},
        {"volumedown", {"voldown"}},
        {"audioplay", {"playpause", "mediaplaypause", "mediaplay", "play"}},
        {"audiostop", {"mediastop"}},
        {"audionext", {"nexttrack", "medianext", "medianexttrack"}},
        {"audioprev", {"prevtrack", "previoustrack", "mediaprev", "mediaprevioustrack"}},
        {"ac_back", {"browserback"}},
        {"ac_forward", {"browserforward"}},
        {"ac_refresh", {"browserrefresh"}},
        {"ac_home", {"browserhome"}},
        {"ac_bookmarks", {"bookmarks", "browserfavorites", "favorites"}},
        {"calculator", {"calc"}},
        {"computer", {"mycomputer"}},
        {"mail", {"email"}},
    };
    return table;
}

QString normalized(const QString& name) {
    QString out;
    out.reserve(name.size());
    for (const QChar ch : name) {
        if (ch != QLatin1Char(' ') && ch != QLatin1Char('_') && ch != QLatin1Char('-')) {
            out += ch.toLower();
        }
    }
    return out;
}

const QHash<QString, QString>& names() {
    static const QHash<QString, QString> table = [] {
        QHash<QString, QString> out;
        for (const auto& qcode : KeyNames::qcodes()) {
            out.insert(normalized(qcode), qcode);
        }
        for (const auto& alias : alias_table()) {
            for (const char* name : alias.names) {
                out.insert(normalized(QString::fromLatin1(name)), QString::fromLatin1(alias.qcode));
            }
        }
        return out;
    }();
    return table;
}

std::optional<QString> character_key(QChar ch) {
    static const QHash<QChar, QString> keys{
        {QLatin1Char('-'), QStringLiteral("minus")},
        {QLatin1Char('='), QStringLiteral("equal")},
        {QLatin1Char('['), QStringLiteral("bracket_left")},
        {QLatin1Char(']'), QStringLiteral("bracket_right")},
        {QLatin1Char(';'), QStringLiteral("semicolon")},
        {QLatin1Char('\''), QStringLiteral("apostrophe")},
        {QLatin1Char('`'), QStringLiteral("grave_accent")},
        {QLatin1Char('\\'), QStringLiteral("backslash")},
        {QLatin1Char(','), QStringLiteral("comma")},
        {QLatin1Char('.'), QStringLiteral("dot")},
        {QLatin1Char('/'), QStringLiteral("slash")},
        {QLatin1Char(' '), QStringLiteral("spc")},
    };
    if (const auto it = keys.find(ch); it != keys.end()) {
        return *it;
    }
    return std::nullopt;
}

}  // namespace

const QStringList& KeyNames::qcodes() {
    static const QStringList all =
        QStringLiteral(
            "shift shift_r alt alt_r ctrl ctrl_r menu esc 1 2 3 4 5 6 7 8 9 0 minus equal "
            "backspace tab q w e r t y u i o p bracket_left bracket_right ret a s d f g h j k l "
            "semicolon apostrophe grave_accent backslash z x c v b n m comma dot slash asterisk "
            "spc "
            "caps_lock f1 f2 f3 f4 f5 f6 f7 f8 f9 f10 num_lock scroll_lock kp_divide kp_multiply "
            "kp_subtract kp_add kp_enter kp_decimal sysrq kp_0 kp_1 kp_2 kp_3 kp_4 kp_5 kp_6 kp_7 "
            "kp_8 kp_9 less f11 f12 print home pgup pgdn end left up down right insert delete stop "
            "again props undo front copy open paste find cut lf help meta_l meta_r compose pause "
            "ro "
            "hiragana henkan yen muhenkan katakanahiragana kp_comma kp_equals power sleep wake "
            "audionext audioprev audiostop audioplay audiomute volumeup volumedown mediaselect "
            "mail "
            "calculator computer ac_home ac_back ac_forward ac_refresh ac_bookmarks lang1 lang2 "
            "f13 "
            "f14 f15 f16 f17 f18 f19 f20 f21 f22 f23 f24")
            .split(QLatin1Char(' '));
    return all;
}

QStringList KeyNames::aliases() {
    QStringList out;
    for (const auto& alias : alias_table()) {
        QStringList names;
        for (const char* name : alias.names) {
            names << QString::fromLatin1(name);
        }
        out << QStringLiteral("%1 (%2)").arg(names.join(QLatin1Char('/')),
                                             QString::fromLatin1(alias.qcode));
    }
    return out;
}

std::optional<QString> KeyNames::qcode(const QString& name) {
    if (name.size() == 1) {
        if (auto key = character_key(name.front())) {
            return key;
        }
    }
    const auto& table = names();
    if (const auto it = table.find(normalized(name)); it != table.end()) {
        return *it;
    }
    return std::nullopt;
}

std::optional<QStringList> KeyNames::chord(const QString& text, QString* error) {
    if (text.trimmed().isEmpty() && text != QLatin1String(" ")) {
        *error = QStringLiteral("no key given");
        return std::nullopt;
    }
    QStringList keys;
    for (const QString& part : text.split(QLatin1Char('+'))) {
        // Spaces around names are for reading, but a space alone is the space bar.
        const QString name = part == QLatin1String(" ") ? part : part.trimmed();
        if (name.isEmpty()) {
            *error = QStringLiteral("\"%1\" has an empty key; the numpad's + is plus").arg(text);
            return std::nullopt;
        }
        const auto key = qcode(name);
        if (!key) {
            *error = QStringLiteral("no key is named \"%1\"").arg(name);
            return std::nullopt;
        }
        if (keys.contains(*key)) {
            *error = QStringLiteral("\"%1\" names %2 twice").arg(text, *key);
            return std::nullopt;
        }
        keys << *key;
    }
    return keys;
}

std::optional<QVector<QStringList>> KeyNames::sequence(const QStringList& entries, QString* error) {
    QVector<QStringList> chords;
    for (const QString& entry : entries) {
        // A lone space is the space bar; anywhere else spaces separate chords.
        const QStringList words = entry == QLatin1String(" ")
                                      ? QStringList{entry}
                                      : entry.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        for (const QString& word : words) {
            auto keys = chord(word, error);
            if (!keys) {
                return std::nullopt;
            }
            chords.push_back(std::move(*keys));
        }
    }
    if (chords.isEmpty()) {
        *error = QStringLiteral("no key given");
        return std::nullopt;
    }
    return chords;
}

}  // namespace lsw::host::services::automation
