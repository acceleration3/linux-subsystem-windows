#pragma once

#include <QString>
#include <QStringList>
#include <QVector>
#include <optional>

namespace lsw::host::services::automation {

// Key names as people and scripts write them, turned into QEMU's key codes (QKeyCode, as
// input-send-event takes them). A name is matched in any case, with spaces, dashes and
// underscores ignored: a qcode itself (ctrl_r, kp_1, f13, audiomute), a character printed on a US
// keyboard's key without shift (a, 7, -, =, [, ], ;, ', `, \, ",", ., /), or an alias (win,
// enter, escape, pageup, printscreen, menu, volumeup...). Keys are physical: "A" is the a key,
// and a shifted character is shift+<its key>.
class KeyNames {
public:
    [[nodiscard]] static std::optional<QString> qcode(const QString& name);

    // "ctrl+shift+esc": the keys pressed together, in this order, and released in reverse.
    [[nodiscard]] static std::optional<QStringList> chord(const QString& text, QString* error);

    // Chords pressed one after the other; each entry may hold several, separated by spaces
    // ("ctrl+a delete").
    [[nodiscard]] static std::optional<QVector<QStringList>> sequence(const QStringList& entries,
                                                                      QString* error);

    // Every QKeyCode of QEMU 11 but unmapped.
    [[nodiscard]] static const QStringList& qcodes();

    // The aliases, for help texts: "win (meta_l)", ...
    [[nodiscard]] static QStringList aliases();
};

}  // namespace lsw::host::services::automation
