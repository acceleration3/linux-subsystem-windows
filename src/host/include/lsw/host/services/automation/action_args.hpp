#pragma once

#include <QRect>
#include <QString>
#include <QStringList>
#include <chrono>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>

namespace lsw::host::services::automation {

// Reads an action's arguments once ActionSpecs::validate has accepted them.
class ActionArgs {
public:
    explicit ActionArgs(const nlohmann::json& args) : args_(args) {}

    [[nodiscard]] bool has(const char* key) const;

    [[nodiscard]] std::int64_t integer(const char* key, std::int64_t fallback) const;

    [[nodiscard]] std::chrono::milliseconds ms(const char* key,
                                               std::chrono::milliseconds fallback) const;

    // false when absent.
    [[nodiscard]] bool flag(const char* key) const;

    [[nodiscard]] std::optional<bool> boolean(const char* key) const;

    [[nodiscard]] QString text(const char* key, const QString& fallback = {}) const;

    // A text or a list of texts.
    [[nodiscard]] QStringList texts(const char* key) const;

    [[nodiscard]] std::optional<QRect> rect(const char* key) const;

    // null when absent.
    [[nodiscard]] const nlohmann::json& raw(const char* key) const;

private:
    const nlohmann::json& args_;
};

}  // namespace lsw::host::services::automation
