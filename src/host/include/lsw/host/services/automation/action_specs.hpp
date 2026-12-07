#pragma once

#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>
#include <cstdint>
#include <nlohmann/json_fwd.hpp>
#include <optional>

namespace lsw::host::services::automation {

// The automation vocabulary: every action, its fields and their help. The MCP tools' schemas
// and descriptions, the macro validator and `lsw-manager auto actions` are all made from it, so
// a field means the same thing wherever it is written.
class ActionSpecs {
public:
    enum class Kind : std::uint8_t {
        Integer,
        Boolean,
        String,
        // An hwnd, or an object of WindowQuery's keys naming the topmost window that matches.
        Window,
        // A chord or several ("ctrl+a delete"), or a list of them.
        Keys,
        // {"x", "y", "width", "height"}.
        Rect,
    };

    struct Field {
        QString name;
        Kind kind = Kind::String;
        QString help;
        bool required = false;
        QStringList choices;
        std::optional<std::int64_t> least;
        std::optional<std::int64_t> most;
    };

    struct Spec {
        QString name;
        QString summary;
        QVector<Field> fields;
    };

    [[nodiscard]] static const QVector<Spec>& all();

    [[nodiscard]] static const Spec* find(const QString& action);

    // Empty when args suit the action, why not otherwise.
    [[nodiscard]] static QString validate(const QString& action, const nlohmann::json& args);

    // validate for a macro step, whose texts "$name" and "$name.key" stand for what an earlier
    // step captured: accepted for any field when name is one of captures. "$$" starts a text
    // that begins with "$".
    [[nodiscard]] static QString validate_step(const QString& action, const nlohmann::json& args,
                                               const QSet<QString>& captures);

    // Whether the action needs Windows' agent with these arguments; the rest go through QEMU
    // alone and work before Windows runs.
    [[nodiscard]] static bool needs_agent(const QString& action, const nlohmann::json& args);

    // The JSON Schema of an action's arguments.
    [[nodiscard]] static nlohmann::json schema(const Spec& spec);

    // Every action with its fields, as text.
    [[nodiscard]] static QString reference();

    // The capture a "$name" or "$name.key" text names, empty for any other value.
    [[nodiscard]] static QString capture_of(const nlohmann::json& value);
};

}  // namespace lsw::host::services::automation
