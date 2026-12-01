#include "lsw/host/services/winget/yaml_lite.hpp"

#include <QStringList>
#include <vector>

namespace lsw::host::services::winget {

namespace {

using nlohmann::json;

struct Line {
    int indent = 0;
    QString text;
    QString raw;
    bool blank = false;
};

bool is_item(const QString& text) {
    return text.startsWith(QLatin1Char('-')) &&
           (text.size() == 1 || text[1] == QLatin1Char(' ') || text[1] == QLatin1Char('\t'));
}

// "key: rest" or "key:" outside quotes; quoted keys are unquoted.
bool split_key(const QString& text, QString* key, QString* rest) {
    qsizetype colon = -1;
    if (text.startsWith(QLatin1Char('"')) || text.startsWith(QLatin1Char('\''))) {
        const QChar quote = text[0];
        qsizetype i = 1;
        for (; i < text.size(); ++i) {
            if (text[i] == QLatin1Char('\\') && quote == QLatin1Char('"')) {
                ++i;
            } else if (text[i] == quote) {
                if (quote == QLatin1Char('\'') && i + 1 < text.size() &&
                    text[i + 1] == QLatin1Char('\'')) {
                    ++i;
                    continue;
                }
                break;
            }
        }
        if (i + 1 >= text.size() || text[i + 1] != QLatin1Char(':')) {
            return false;
        }
        colon = i + 1;
        *key = text.mid(1, i - 1);
        if (quote == QLatin1Char('\'')) {
            key->replace(QStringLiteral("''"), QStringLiteral("'"));
        }
    } else {
        if (text.startsWith(QLatin1Char('[')) || text.startsWith(QLatin1Char('{')) ||
            text.startsWith(QLatin1Char('#'))) {
            return false;
        }
        for (qsizetype i = 0; i < text.size(); ++i) {
            if (text[i] == QLatin1Char('#') && i > 0 && text[i - 1] == QLatin1Char(' ')) {
                return false;
            }
            if (text[i] == QLatin1Char(':') &&
                (i + 1 == text.size() || text[i + 1] == QLatin1Char(' ') ||
                 text[i + 1] == QLatin1Char('\t'))) {
                colon = i;
                break;
            }
        }
        if (colon <= 0) {
            return false;
        }
        *key = text.left(colon).trimmed();
    }
    if (colon + 1 < text.size() && text[colon + 1] != QLatin1Char(' ') &&
        text[colon + 1] != QLatin1Char('\t')) {
        return false;
    }
    *rest = text.mid(colon + 1).trimmed();
    return true;
}

QString strip_comment(const QString& plain) {
    for (qsizetype i = 0; i < plain.size(); ++i) {
        if (plain[i] == QLatin1Char('#') &&
            (i == 0 || plain[i - 1] == QLatin1Char(' ') || plain[i - 1] == QLatin1Char('\t'))) {
            return plain.left(i).trimmed();
        }
    }
    return plain.trimmed();
}

void append_code_point(QString& out, char32_t code) {
    out += QString::fromUcs4(&code, 1);
}

// Folds the line breaks of a flow scalar: a break between text becomes a space, each empty line
// a newline, and the spaces around a break go.
void fold_break(const QString& in, qsizetype& i, QString& out) {
    while (!out.isEmpty() && (out.back() == QLatin1Char(' ') || out.back() == QLatin1Char('\t'))) {
        out.chop(1);
    }
    int empties = 0;
    ++i;
    for (;;) {
        while (i < in.size() && (in[i] == QLatin1Char(' ') || in[i] == QLatin1Char('\t'))) {
            ++i;
        }
        if (i < in.size() && in[i] == QLatin1Char('\n')) {
            ++empties;
            ++i;
            continue;
        }
        break;
    }
    out += empties == 0 ? QStringLiteral(" ") : QString(empties, QLatin1Char('\n'));
    --i;
}

class Parser {
public:
    explicit Parser(const QString& text) {
        for (QString raw : text.split(QLatin1Char('\n'))) {
            if (raw.endsWith(QLatin1Char('\r'))) {
                raw.chop(1);
            }
            Line line;
            line.raw = raw;
            while (line.indent < raw.size() && raw[line.indent] == QLatin1Char(' ')) {
                ++line.indent;
            }
            line.text = raw.mid(line.indent);
            while (!line.text.isEmpty() && (line.text.back() == QLatin1Char(' ') ||
                                            line.text.back() == QLatin1Char('\t'))) {
                line.text.chop(1);
            }
            line.blank = line.text.isEmpty() || line.text.startsWith(QLatin1Char('#')) ||
                         (line.indent == 0 &&
                          (line.text == QLatin1String("---") || line.text == QLatin1String("...") ||
                           line.text.startsWith(QLatin1Char('%'))));
            lines_.push_back(std::move(line));
        }
    }

    std::optional<json> document() {
        json out = node(-1);
        skip_blank();
        if (error_.isEmpty() && at_ < lines_.size()) {
            fail(QStringLiteral("unexpected text"));
        }
        if (!error_.isEmpty()) {
            return std::nullopt;
        }
        return out;
    }

    [[nodiscard]] const QString& error() const noexcept { return error_; }

private:
    json fail(const QString& why) {
        if (error_.isEmpty()) {
            error_ = QStringLiteral("line %1: %2").arg(at_ + 1).arg(why);
        }
        at_ = lines_.size();
        return nullptr;
    }

    void skip_blank() {
        while (at_ < lines_.size() && lines_[at_].blank) {
            ++at_;
        }
    }

    json node(int parent) {
        skip_blank();
        if (at_ >= lines_.size() || lines_[at_].indent <= parent) {
            return nullptr;
        }
        const Line& line = lines_[at_];
        if (is_item(line.text)) {
            return sequence(line.indent);
        }
        QString key;
        QString rest;
        if (split_key(line.text, &key, &rest)) {
            return mapping(line.indent);
        }
        const QString first = line.text;
        ++at_;
        return scalar(first, parent);
    }

    json mapping(int indent) {
        json out = json::object();
        for (;;) {
            skip_blank();
            if (at_ >= lines_.size() || lines_[at_].indent < indent) {
                break;
            }
            const Line& line = lines_[at_];
            if (line.indent > indent) {
                return fail(QStringLiteral("unexpected indentation"));
            }
            if (is_item(line.text)) {
                break;
            }
            QString key;
            QString rest;
            if (!split_key(line.text, &key, &rest)) {
                return fail(QStringLiteral("expected a key"));
            }
            ++at_;
            json value = value_of(rest, indent);
            if (!error_.isEmpty()) {
                return nullptr;
            }
            out[key.toStdString()] = std::move(value);
        }
        return out;
    }

    json sequence(int indent) {
        json out = json::array();
        for (;;) {
            skip_blank();
            if (at_ >= lines_.size() || lines_[at_].indent != indent ||
                !is_item(lines_[at_].text)) {
                break;
            }
            Line& line = lines_[at_];
            int offset = 1;
            while (offset < line.text.size() && (line.text[offset] == QLatin1Char(' ') ||
                                                 line.text[offset] == QLatin1Char('\t'))) {
                ++offset;
            }
            const QString content = line.text.mid(offset);
            QString key;
            QString rest;
            if (content.isEmpty() || content.startsWith(QLatin1Char('#'))) {
                ++at_;
                out.push_back(node(indent));
            } else if (is_item(content) || split_key(content, &key, &rest)) {
                line.indent += offset;
                line.text = content;
                out.push_back(node(indent));
            } else {
                ++at_;
                out.push_back(value_of(content, indent));
            }
            if (!error_.isEmpty()) {
                return nullptr;
            }
        }
        return out;
    }

    json value_of(const QString& rest, int indent) {
        if (rest.isEmpty() || rest.startsWith(QLatin1Char('#'))) {
            skip_blank();
            if (at_ < lines_.size() && lines_[at_].indent > indent) {
                return node(indent);
            }
            if (at_ < lines_.size() && lines_[at_].indent == indent && is_item(lines_[at_].text)) {
                return sequence(indent);
            }
            return nullptr;
        }
        if (rest.startsWith(QLatin1Char('|')) || rest.startsWith(QLatin1Char('>'))) {
            return block(rest, indent);
        }
        if (rest.startsWith(QLatin1Char('&')) || rest.startsWith(QLatin1Char('*')) ||
            rest.startsWith(QLatin1Char('!'))) {
            return fail(QStringLiteral("anchors, aliases and tags are not supported"));
        }
        return scalar(rest, indent);
    }

    // The scalar that starts with first; at_ is on the line after first's.
    json scalar(const QString& first, int parent) {
        if (first.startsWith(QLatin1Char('"')) || first.startsWith(QLatin1Char('\''))) {
            return quoted(first, parent);
        }
        if (first.startsWith(QLatin1Char('[')) || first.startsWith(QLatin1Char('{'))) {
            return flow(first, parent);
        }
        QString out = strip_comment(first);
        int empties = 0;
        while (at_ < lines_.size()) {
            const Line& line = lines_[at_];
            if (line.text.isEmpty()) {
                ++empties;
                ++at_;
                continue;
            }
            if (line.indent <= parent || line.text.startsWith(QLatin1Char('#'))) {
                break;
            }
            out += empties == 0 ? QStringLiteral(" ") : QString(empties, QLatin1Char('\n'));
            out += strip_comment(line.text);
            empties = 0;
            ++at_;
        }
        if (out == QLatin1String("~") || out == QLatin1String("null") ||
            out == QLatin1String("Null") || out == QLatin1String("NULL")) {
            return nullptr;
        }
        return out.toStdString();
    }

    // Joins first and the lines after it until the closing quote, then decodes.
    json quoted(const QString& first, int parent) {
        const QChar quote = first[0];
        QString joined = first;
        qsizetype close = -1;
        qsizetype scan = 1;
        for (;;) {
            for (qsizetype i = scan; i < joined.size(); ++i) {
                if (quote == QLatin1Char('"') && joined[i] == QLatin1Char('\\')) {
                    ++i;
                } else if (joined[i] == quote) {
                    if (quote == QLatin1Char('\'') && i + 1 < joined.size() &&
                        joined[i + 1] == QLatin1Char('\'')) {
                        ++i;
                        continue;
                    }
                    close = i;
                    break;
                }
            }
            if (close >= 0) {
                break;
            }
            if (at_ >= lines_.size() ||
                (!lines_[at_].text.isEmpty() && lines_[at_].indent <= parent)) {
                return fail(QStringLiteral("a quoted scalar does not end"));
            }
            scan = joined.size() + 1;
            joined += QLatin1Char('\n') + lines_[at_].text;
            ++at_;
        }
        const QString after = joined.mid(close + 1).trimmed();
        if (!after.isEmpty() && !after.startsWith(QLatin1Char('#'))) {
            return fail(QStringLiteral("text after a quoted scalar"));
        }
        const QString body = joined.mid(1, close - 1);
        return (quote == QLatin1Char('"') ? double_quoted(body) : single_quoted(body))
            .toStdString();
    }

    static QString single_quoted(const QString& in) {
        QString out;
        for (qsizetype i = 0; i < in.size(); ++i) {
            if (in[i] == QLatin1Char('\'') && i + 1 < in.size() && in[i + 1] == QLatin1Char('\'')) {
                out += QLatin1Char('\'');
                ++i;
            } else if (in[i] == QLatin1Char('\n')) {
                fold_break(in, i, out);
            } else {
                out += in[i];
            }
        }
        return out;
    }

    QString double_quoted(const QString& in) {
        QString out;
        for (qsizetype i = 0; i < in.size(); ++i) {
            const QChar c = in[i];
            if (c == QLatin1Char('\n')) {
                fold_break(in, i, out);
                continue;
            }
            if (c != QLatin1Char('\\') || i + 1 >= in.size()) {
                out += c;
                continue;
            }
            const QChar e = in[++i];
            const auto hex = [&](int digits) {
                bool ok = false;
                const uint code = in.mid(i + 1, digits).toUInt(&ok, 16);
                if (!ok || i + digits >= in.size()) {
                    fail(QStringLiteral("a bad \\x, \\u or \\U escape"));
                    return;
                }
                append_code_point(out, static_cast<char32_t>(code));
                i += digits;
            };
            switch (e.unicode()) {
            case '0':
                out += QChar(0);
                break;
            case 'a':
                out += QChar(7);
                break;
            case 'b':
                out += QChar(8);
                break;
            case 't':
            case '\t':
                out += QLatin1Char('\t');
                break;
            case 'n':
                out += QLatin1Char('\n');
                break;
            case 'v':
                out += QChar(11);
                break;
            case 'f':
                out += QChar(12);
                break;
            case 'r':
                out += QLatin1Char('\r');
                break;
            case 'e':
                out += QChar(27);
                break;
            case ' ':
                out += QLatin1Char(' ');
                break;
            case '"':
                out += QLatin1Char('"');
                break;
            case '/':
                out += QLatin1Char('/');
                break;
            case '\\':
                out += QLatin1Char('\\');
                break;
            case 'N':
                out += QChar(0x85);
                break;
            case '_':
                out += QChar(0xA0);
                break;
            case 'L':
                out += QChar(0x2028);
                break;
            case 'P':
                out += QChar(0x2029);
                break;
            case 'x':
                hex(2);
                break;
            case 'u':
                hex(4);
                break;
            case 'U':
                hex(8);
                break;
            case '\n':
                while (i + 1 < in.size() &&
                       (in[i + 1] == QLatin1Char(' ') || in[i + 1] == QLatin1Char('\t'))) {
                    ++i;
                }
                break;
            default:
                fail(QStringLiteral("an unknown escape \\%1").arg(e));
                break;
            }
        }
        return out;
    }

    // [a, b, 'c'] and {} / {a: b}, on one line or several.
    json flow(const QString& first, int parent) {
        const QChar open = first[0];
        const QChar close = open == QLatin1Char('[') ? QLatin1Char(']') : QLatin1Char('}');
        QString joined = strip_comment(first);
        while (!joined.endsWith(close)) {
            if (at_ >= lines_.size() || lines_[at_].indent <= parent) {
                return fail(QStringLiteral("a flow collection does not end"));
            }
            joined += QLatin1Char(' ') + strip_comment(lines_[at_].text);
            ++at_;
        }
        const QString inner = joined.mid(1, joined.size() - 2).trimmed();
        QStringList parts;
        QString part;
        QChar quote;
        for (const QChar c : inner) {
            if (!quote.isNull()) {
                part += c;
                if (c == quote) {
                    quote = QChar();
                }
            } else if (c == QLatin1Char('"') || c == QLatin1Char('\'')) {
                quote = c;
                part += c;
            } else if (c == QLatin1Char('[') || c == QLatin1Char('{')) {
                return fail(QStringLiteral("nested flow collections are not supported"));
            } else if (c == QLatin1Char(',')) {
                parts << part.trimmed();
                part.clear();
            } else {
                part += c;
            }
        }
        if (!part.trimmed().isEmpty()) {
            parts << part.trimmed();
        }
        const auto word = [this](const QString& text) -> json {
            if (text.startsWith(QLatin1Char('"'))) {
                return double_quoted(text.mid(1, text.size() - 2)).toStdString();
            }
            if (text.startsWith(QLatin1Char('\''))) {
                return single_quoted(text.mid(1, text.size() - 2)).toStdString();
            }
            return text.toStdString();
        };
        if (open == QLatin1Char('[')) {
            json out = json::array();
            for (const auto& p : parts) {
                out.push_back(word(p));
            }
            return out;
        }
        json out = json::object();
        for (const auto& p : parts) {
            QString key;
            QString rest;
            if (!split_key(p, &key, &rest)) {
                return fail(QStringLiteral("a flow mapping entry has no key"));
            }
            out[key.toStdString()] = rest.isEmpty() ? json(nullptr) : word(rest);
        }
        return out;
    }

    json block(const QString& header, int parent) {
        const bool folded = header.startsWith(QLatin1Char('>'));
        char chomp = 'c';
        int explicit_indent = 0;
        for (const QChar c : strip_comment(header.mid(1))) {
            if (c == QLatin1Char('-') || c == QLatin1Char('+')) {
                chomp = static_cast<char>(c.unicode());
            } else if (c.isDigit()) {
                explicit_indent = c.digitValue();
            } else {
                return fail(QStringLiteral("a bad block scalar header"));
            }
        }
        int content = explicit_indent > 0 ? std::max(parent, 0) + explicit_indent : -1;
        QStringList kept;
        while (at_ < lines_.size()) {
            const Line& line = lines_[at_];
            if (line.text.isEmpty()) {
                kept << QString{};
                ++at_;
                continue;
            }
            if (line.indent <= parent) {
                break;
            }
            if (content < 0) {
                content = line.indent;
            }
            if (line.indent < content) {
                break;
            }
            kept << line.raw.mid(content);
            ++at_;
        }
        int trailing = 0;
        while (!kept.isEmpty() && kept.back().isEmpty()) {
            kept.removeLast();
            ++trailing;
        }
        QString out;
        if (!folded) {
            out = kept.join(QLatin1Char('\n'));
        } else {
            bool previous_text = false;
            for (const auto& text : kept) {
                if (text.isEmpty()) {
                    out += QLatin1Char('\n');
                    previous_text = false;
                    continue;
                }
                const bool more = text.startsWith(QLatin1Char(' '));
                if (!out.isEmpty() && !out.endsWith(QLatin1Char('\n'))) {
                    out += previous_text && !more ? QStringLiteral(" ") : QStringLiteral("\n");
                }
                out += text;
                previous_text = !more;
            }
        }
        if (!kept.isEmpty()) {
            if (chomp == 'c') {
                out += QLatin1Char('\n');
            } else if (chomp == '+') {
                out += QString(trailing + 1, QLatin1Char('\n'));
            }
        }
        return out.toStdString();
    }

    std::vector<Line> lines_;
    std::size_t at_ = 0;
    QString error_;
};

}  // namespace

std::optional<nlohmann::json> parse_yaml(const QByteArray& text, QString* error) {
    QString decoded = QString::fromUtf8(text);
    if (decoded.startsWith(QChar(0xFEFF))) {
        decoded.remove(0, 1);
    }
    Parser parser(decoded);
    auto out = parser.document();
    if (!out && error != nullptr) {
        *error = parser.error();
    }
    return out;
}

}  // namespace lsw::host::services::winget
