#include "lsw/host/services/automation/action_args.hpp"

namespace lsw::host::services::automation {

namespace {

std::int64_t integer_of(const nlohmann::json& value) {
    return value.is_number_integer() ? value.get<std::int64_t>()
                                     : static_cast<std::int64_t>(value.get<double>());
}

}  // namespace

bool ActionArgs::has(const char* key) const {
    return args_.is_object() && args_.contains(key);
}

const nlohmann::json& ActionArgs::raw(const char* key) const {
    static const nlohmann::json absent;
    if (!args_.is_object()) {
        return absent;
    }
    const auto it = args_.find(key);
    return it == args_.end() ? absent : *it;
}

std::int64_t ActionArgs::integer(const char* key, std::int64_t fallback) const {
    const auto& value = raw(key);
    return value.is_number() ? integer_of(value) : fallback;
}

std::chrono::milliseconds ActionArgs::ms(const char* key,
                                         std::chrono::milliseconds fallback) const {
    return std::chrono::milliseconds(integer(key, fallback.count()));
}

bool ActionArgs::flag(const char* key) const {
    return boolean(key).value_or(false);
}

std::optional<bool> ActionArgs::boolean(const char* key) const {
    const auto& value = raw(key);
    return value.is_boolean() ? std::optional<bool>(value.get<bool>()) : std::nullopt;
}

QString ActionArgs::text(const char* key, const QString& fallback) const {
    const auto& value = raw(key);
    return value.is_string() ? QString::fromStdString(value.get<std::string>()) : fallback;
}

QStringList ActionArgs::texts(const char* key) const {
    const auto& value = raw(key);
    QStringList out;
    if (value.is_string()) {
        out << QString::fromStdString(value.get<std::string>());
    } else if (value.is_array()) {
        for (const auto& entry : value) {
            if (entry.is_string()) {
                out << QString::fromStdString(entry.get<std::string>());
            }
        }
    }
    return out;
}

std::optional<QRect> ActionArgs::rect(const char* key) const {
    const auto& value = raw(key);
    if (!value.is_object()) {
        return std::nullopt;
    }
    const auto part = [&value](const char* name) {
        const auto it = value.find(name);
        return it != value.end() && it->is_number() ? static_cast<int>(integer_of(*it)) : 0;
    };
    return QRect(part("x"), part("y"), part("width"), part("height"));
}

}  // namespace lsw::host::services::automation
