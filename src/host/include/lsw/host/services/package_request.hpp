#pragma once

#include "lsw/host/services/package_packs.hpp"
#include "lsw/host/services/package_wire.hpp"

#include <QString>
#include <QStringList>
#include <QVector>
#include <cstdint>
#include <optional>

namespace lsw::host::services::pkg {

// One package operation as both front ends name it. The CLI parses its words into a Request
// with from_cli(), the manager builds one from its queue or a button, and both hand it to
// PackagesService::run(). words() turns it back into the CLI's own syntax, which is what the
// manager shows as "Same from a terminal", so the preview and the CLI cannot drift apart.
struct Request {
    enum class Verb : std::uint8_t { Install, Upgrade, Uninstall, Pin, Unpin };

    Verb verb = Verb::Install;
    QVector<PackRef> refs;
    bool all = false;
    Scope scope = Scope::Default;
    bool interactive = false;

    [[nodiscard]] QStringList words() const;
    [[nodiscard]] QString command_line() const;

    struct CliInput {
        QStringList positional;
        QString scope;
        QString version;
        bool interactive = false;
        bool all = false;
    };

    [[nodiscard]] static std::optional<Request> from_cli(Verb verb, const CliInput& input,
                                                         QString* error);

    [[nodiscard]] static QString verb_word(Verb verb);
};

// "lsw pkg" followed by the words, quoted for a POSIX shell where needed.
[[nodiscard]] QString command_line(const QStringList& words);

}  // namespace lsw::host::services::pkg
