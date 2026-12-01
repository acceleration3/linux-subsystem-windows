#pragma once

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QVector>
#include <nlohmann/json_fwd.hpp>

namespace lsw::host::services::pkg {

struct CatalogEntry {
    QString id;
    QString name;
    QString publisher;
    QString category;
    QString why;
    QStringList tags;
    QString color;
    // The site whose icon stands for it when its manifest names none (Razer Synapse 4).
    QString site;
    // True when the manifest's own icon is wrong and the site's stands for it instead.
    bool site_logo = false;

    [[nodiscard]] bool matches(const QString& lowered_query) const;
    [[nodiscard]] nlohmann::json to_json() const;
};

class PackageCatalog {
public:
    PackageCatalog();
    explicit PackageCatalog(const QByteArray& json);

    [[nodiscard]] const QVector<CatalogEntry>& entries() const noexcept { return entries_; }

    [[nodiscard]] const QStringList& categories() const noexcept { return categories_; }

    [[nodiscard]] const CatalogEntry* find(const QString& id) const;

    [[nodiscard]] QVector<CatalogEntry> search(const QString& query,
                                               const QString& category = {}) const;

    [[nodiscard]] int count(const QString& category, const QString& query = {}) const;

    [[nodiscard]] QString category_of(const QString& word) const;

    [[nodiscard]] static QString monogram(const QString& name);

    [[nodiscard]] static QString color_for(const QString& id);

    [[nodiscard]] QString color_of(const QString& id) const;

private:
    QVector<CatalogEntry> entries_;
    QStringList categories_;
};

}  // namespace lsw::host::services::pkg
