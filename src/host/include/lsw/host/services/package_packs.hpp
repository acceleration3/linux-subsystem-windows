#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>
#include <nlohmann/json_fwd.hpp>
#include <optional>

namespace lsw::host::services::pkg {

struct PackRef {
    QString id;
    QString version;
    QString source;

    [[nodiscard]] static std::optional<PackRef> parse(const QString& word);
    [[nodiscard]] QString word() const;

    [[nodiscard]] bool operator==(const PackRef&) const = default;
};

struct Pack {
    QString name;
    QString description;
    QVector<PackRef> packages;
    bool starter = false;

    [[nodiscard]] bool contains(const QString& id) const;
    [[nodiscard]] nlohmann::json to_json() const;
    [[nodiscard]] static std::optional<Pack> from_json(const nlohmann::json& body);
};

class PackStore {
public:
    explicit PackStore(QString dir);

    [[nodiscard]] const QString& dir() const noexcept { return dir_; }

    [[nodiscard]] QVector<Pack> user() const;

    [[nodiscard]] const QVector<Pack>& starters() const noexcept { return starters_; }

    [[nodiscard]] QVector<Pack> all() const;

    [[nodiscard]] std::optional<Pack> find(const QString& name) const;

    bool save(const Pack& pack, QString* error = nullptr);
    bool remove(const QString& name, QString* error = nullptr);
    bool rename(const QString& from, const QString& to, QString* error = nullptr);

    [[nodiscard]] QString path_of(const QString& name) const;

    [[nodiscard]] static std::optional<Pack>
    parse_import(const QByteArray& data, const QString& fallback_name, QString* error = nullptr);

    static bool write_file(const Pack& pack, const QString& path, QString* error = nullptr);

    [[nodiscard]] static QString file_stem(const QString& name);

private:
    QString dir_;
    QVector<Pack> starters_;
};

}  // namespace lsw::host::services::pkg
