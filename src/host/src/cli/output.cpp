#include "lsw/host/cli/output.hpp"

#include <algorithm>
#include <nlohmann/json.hpp>
#include <unistd.h>

namespace lsw::host::cli {

namespace {

const char* code_of(Output::Tone tone) {
    switch (tone) {
    case Output::Tone::Faint:
        return "\033[2m";
    case Output::Tone::Ok:
        return "\033[32m";
    case Output::Tone::Warn:
        return "\033[33m";
    case Output::Tone::Bad:
        return "\033[31m";
    case Output::Tone::Info:
        return "\033[34m";
    case Output::Tone::Bold:
        return "\033[1m";
    case Output::Tone::Plain:
        break;
    }
    return "";
}

}  // namespace

Output::Output(std::FILE* out, std::FILE* err, bool json) : out_(out), err_(err), json_(json) {
    out_tty_ = ::isatty(::fileno(out)) != 0;
    err_tty_ = ::isatty(::fileno(err)) != 0;
    color_ = qEnvironmentVariableIsEmpty("NO_COLOR");
}

Output Output::standard(bool json) {
    return Output(stdout, stderr, json);
}

void Output::force_tty(bool out_tty, bool err_tty) {
    out_tty_ = out_tty;
    err_tty_ = err_tty;
}

QString Output::paint(const QString& text, Tone tone, bool tty) const {
    if (!tty || !color_ || tone == Tone::Plain || text.isEmpty()) {
        return text;
    }
    return QString::fromLatin1(code_of(tone)) + text + QStringLiteral("\033[0m");
}

void Output::write(std::FILE* stream, const QString& text) {
    const QByteArray bytes = text.toUtf8();
    (void)std::fwrite(bytes.constData(), 1, static_cast<std::size_t>(bytes.size()), stream);
    (void)std::fflush(stream);
}

void Output::table(const QStringList& headers, const QVector<QStringList>& rows,
                   const QString& foot) {
    if (json_) {
        return;
    }
    progress_done();
    if (!out_tty_) {
        for (const auto& row : rows) {
            write(out_, row.join(QLatin1Char('\t')) + QLatin1Char('\n'));
        }
        return;
    }
    QVector<qsizetype> widths(headers.size(), 0);
    for (int c = 0; c < headers.size(); ++c) {
        widths[c] = headers[c].size();
    }
    for (const auto& row : rows) {
        for (int c = 0; c < row.size() && c < widths.size(); ++c) {
            widths[c] = std::max(widths[c], row[c].size());
        }
    }
    const auto render = [&](const QStringList& cells) {
        QString text;
        for (int c = 0; c < cells.size(); ++c) {
            const bool last = c == cells.size() - 1;
            text += last ? cells[c] : cells[c].leftJustified(widths[c] + 3);
        }
        while (text.endsWith(QLatin1Char(' '))) {
            text.chop(1);
        }
        return text;
    };
    write(out_, paint(render(headers), Tone::Faint, true) + QLatin1Char('\n'));
    for (const auto& row : rows) {
        write(out_, render(row) + QLatin1Char('\n'));
    }
    if (!foot.isEmpty()) {
        write(out_, paint(foot, Tone::Faint, true) + QLatin1Char('\n'));
    }
}

void Output::line(const QString& text, Tone tone) {
    if (json_) {
        return;
    }
    progress_done();
    write(out_, paint(text, tone, out_tty_) + QLatin1Char('\n'));
}

void Output::document(const nlohmann::json& body) {
    if (!json_) {
        return;
    }
    progress_done();
    write(out_, QString::fromStdString(body.dump(2)) + QLatin1Char('\n'));
}

void Output::raw(const QString& text) {
    progress_done();
    write(out_, text);
}

void Output::binary(const QByteArray& bytes) {
    progress_done();
    (void)std::fwrite(bytes.constData(), 1, static_cast<std::size_t>(bytes.size()), out_);
    (void)std::fflush(out_);
}

void Output::progress(const QString& text) {
    if (err_tty_) {
        write(err_, QStringLiteral("\r\033[K") + paint(text, Tone::Faint, true));
        progress_open_ = true;
    } else {
        write(err_, text + QLatin1Char('\n'));
    }
}

void Output::progress_done() {
    if (progress_open_) {
        write(err_, QStringLiteral("\r\033[K"));
        progress_open_ = false;
    }
}

void Output::note(const QString& text) {
    progress_done();
    write(err_, text + QLatin1Char('\n'));
}

void Output::error(const QString& text, const QString& hint) {
    progress_done();
    QString line = paint(QStringLiteral("error:"), Tone::Bad, err_tty_) + QLatin1Char(' ') + text;
    if (!hint.isEmpty()) {
        line += QLatin1Char(' ') + paint(hint, Tone::Faint, err_tty_);
    }
    write(err_, line + QLatin1Char('\n'));
}

}  // namespace lsw::host::cli
