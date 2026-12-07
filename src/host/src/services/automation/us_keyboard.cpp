#include "lsw/host/services/automation/us_keyboard.hpp"

#include <QHash>

namespace lsw::host::services::automation {

namespace {

const QHash<QChar, UsKeyboard::Stroke>& symbols() {
    static const QHash<QChar, UsKeyboard::Stroke> table = [] {
        QHash<QChar, UsKeyboard::Stroke> out;
        const auto both = [&out](char plain, char shifted, const char* qcode) {
            out.insert(QLatin1Char(plain), {QString::fromLatin1(qcode), false});
            out.insert(QLatin1Char(shifted), {QString::fromLatin1(qcode), true});
        };
        both('1', '!', "1");
        both('2', '@', "2");
        both('3', '#', "3");
        both('4', '$', "4");
        both('5', '%', "5");
        both('6', '^', "6");
        both('7', '&', "7");
        both('8', '*', "8");
        both('9', '(', "9");
        both('0', ')', "0");
        both('-', '_', "minus");
        both('=', '+', "equal");
        both('[', '{', "bracket_left");
        both(']', '}', "bracket_right");
        both(';', ':', "semicolon");
        both('\'', '"', "apostrophe");
        both('`', '~', "grave_accent");
        both('\\', '|', "backslash");
        both(',', '<', "comma");
        both('.', '>', "dot");
        both('/', '?', "slash");
        out.insert(QLatin1Char(' '), {QStringLiteral("spc"), false});
        out.insert(QLatin1Char('\n'), {QStringLiteral("ret"), false});
        out.insert(QLatin1Char('\r'), {QStringLiteral("ret"), false});
        out.insert(QLatin1Char('\t'), {QStringLiteral("tab"), false});
        return out;
    }();
    return table;
}

}  // namespace

std::optional<UsKeyboard::Stroke> UsKeyboard::stroke(QChar ch) {
    if (ch >= QLatin1Char('a') && ch <= QLatin1Char('z')) {
        return Stroke{QString(ch), false};
    }
    if (ch >= QLatin1Char('A') && ch <= QLatin1Char('Z')) {
        return Stroke{QString(ch.toLower()), true};
    }
    if (const auto it = symbols().find(ch); it != symbols().end()) {
        return *it;
    }
    return std::nullopt;
}

UsKeyboard::Plan UsKeyboard::plan(const QString& text) {
    Plan plan;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar ch = text[i];
        if (ch == QLatin1Char('\r') && i + 1 < text.size() && text[i + 1] == QLatin1Char('\n')) {
            continue;
        }
        if (ch.isHighSurrogate() && i + 1 < text.size() && text[i + 1].isLowSurrogate()) {
            const QString pair = text.mid(i, 2);
            if (!plan.skipped.contains(pair)) {
                plan.skipped += pair;
            }
            ++i;
            continue;
        }
        if (const auto key = stroke(ch)) {
            plan.strokes.push_back(*key);
        } else if (!plan.skipped.contains(ch)) {
            plan.skipped += ch;
        }
    }
    return plan;
}

}  // namespace lsw::host::services::automation
