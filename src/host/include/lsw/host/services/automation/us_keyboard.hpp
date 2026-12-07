#pragma once

#include <QString>
#include <QVector>
#include <optional>

namespace lsw::host::services::automation {

// What to press on a US keyboard to type text, for typing with key presses where the agent
// cannot type for us (the login screen, an agent without type_text). Windows turns the keys into
// characters with its own layout, so this types the text only when that layout is US English
// and caps lock is off.
class UsKeyboard {
public:
    struct Stroke {
        QString qcode;
        bool shift = false;
    };

    struct Plan {
        QVector<Stroke> strokes;
        // The characters a US keyboard cannot type, each once, in the order they came.
        QString skipped;
    };

    // "\n", "\r\n" and "\r" are enter, "\t" is tab.
    [[nodiscard]] static std::optional<Stroke> stroke(QChar ch);

    [[nodiscard]] static Plan plan(const QString& text);
};

}  // namespace lsw::host::services::automation
