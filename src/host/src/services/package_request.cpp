#include "lsw/host/services/package_request.hpp"

#include <QRegularExpression>

namespace lsw::host::services::pkg {

namespace {

void fail(QString* error, const QString& why) {
    if (error != nullptr) {
        *error = why;
    }
}

QString quoted(const QString& word) {
    static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9._+@:/=,-]+$"));
    if (plain.match(word).hasMatch()) {
        return word;
    }
    QString out = word;
    out.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
    return QLatin1Char('\'') + out + QLatin1Char('\'');
}

}  // namespace

QString Request::verb_word(Verb verb) {
    switch (verb) {
    case Verb::Upgrade:
        return QStringLiteral("upgrade");
    case Verb::Uninstall:
        return QStringLiteral("uninstall");
    case Verb::Pin:
        return QStringLiteral("pin");
    case Verb::Unpin:
        return QStringLiteral("unpin");
    case Verb::Install:
        break;
    }
    return QStringLiteral("install");
}

QStringList Request::words() const {
    QStringList out{verb_word(verb)};
    if (verb == Verb::Pin) {
        if (!refs.isEmpty()) {
            out << refs.first().id;
            if (!refs.first().version.isEmpty()) {
                out << QStringLiteral("--version") << refs.first().version;
            }
        }
        return out;
    }
    if (verb == Verb::Unpin) {
        if (!refs.isEmpty()) {
            out << refs.first().id;
        }
        return out;
    }
    if (all) {
        out << QStringLiteral("--all");
    } else {
        for (const auto& ref : refs) {
            out << ref.word();
        }
    }
    if (scope != Scope::Default) {
        out << QStringLiteral("--scope") << scope_word(scope);
    }
    if (interactive) {
        out << QStringLiteral("--interactive");
    }
    return out;
}

QString Request::command_line() const {
    return pkg::command_line(words());
}

std::optional<Request> Request::from_cli(Verb verb, const CliInput& input, QString* error) {
    Request request;
    request.verb = verb;
    request.interactive = input.interactive;
    request.all = input.all;
    if (!input.scope.isEmpty()) {
        const auto scope = scope_from(input.scope);
        if (!scope) {
            fail(error, QStringLiteral("--scope takes user or machine, not %1").arg(input.scope));
            return std::nullopt;
        }
        request.scope = *scope;
    }
    if (input.all && verb != Verb::Upgrade) {
        fail(error, QStringLiteral("--all goes with upgrade only"));
        return std::nullopt;
    }
    if (input.all && !input.positional.isEmpty()) {
        fail(error, QStringLiteral("name packages or pass --all, not both"));
        return std::nullopt;
    }
    if (!input.all && input.positional.isEmpty()) {
        fail(error, verb == Verb::Upgrade ? QStringLiteral("name a package, or pass --all")
                                          : QStringLiteral("name a package"));
        return std::nullopt;
    }
    if ((verb == Verb::Pin || verb == Verb::Unpin) && input.positional.size() != 1) {
        fail(error, QStringLiteral("%1 takes one package").arg(verb_word(verb)));
        return std::nullopt;
    }
    for (const auto& word : input.positional) {
        auto ref = PackRef::parse(word);
        if (!ref) {
            fail(error, QStringLiteral("%1 is not a package id").arg(word));
            return std::nullopt;
        }
        if (verb == Verb::Pin && !input.version.isEmpty()) {
            ref->version = input.version;
        }
        if (verb == Verb::Uninstall || verb == Verb::Unpin) {
            ref->version.clear();
        }
        request.refs.push_back(*ref);
    }
    return request;
}

QString command_line(const QStringList& words) {
    QStringList out{QStringLiteral("lsw"), QStringLiteral("pkg")};
    for (const auto& word : words) {
        out << quoted(word);
    }
    return out.join(QLatin1Char(' '));
}

}  // namespace lsw::host::services::pkg
