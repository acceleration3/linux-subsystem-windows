#include "lsw/host/services/package_catalog.hpp"

#include <QFile>
#include <QRegularExpression>
#include <array>
#include <nlohmann/json.hpp>

namespace lsw::host::services::pkg {

namespace {

QString text(const nlohmann::json& body, const char* key) {
    const auto it = body.find(key);
    return it != body.end() && it->is_string() ? QString::fromStdString(it->get<std::string>())
                                               : QString{};
}

QByteArray embedded() {
    QFile file(QStringLiteral(":/lsw/package-catalog.json"));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

constexpr std::array<const char*, 8> kPalette{
    {"#f2794a", "#8b93f0", "#ffc857", "#f2555a", "#4ec98a", "#5aa9f0", "#5ad1e0", "#a78bfa"}};

}  // namespace

bool CatalogEntry::matches(const QString& lowered_query) const {
    if (lowered_query.isEmpty()) {
        return true;
    }
    const QString hay = QStringList{name, id, publisher, tags.join(QLatin1Char(' ')), category}
                            .join(QLatin1Char(' '))
                            .toLower();
    const QStringList words = lowered_query.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (const auto& word : words) {
        if (!hay.contains(word)) {
            return false;
        }
    }
    return true;
}

nlohmann::json CatalogEntry::to_json() const {
    nlohmann::json tags_json = nlohmann::json::array();
    for (const auto& tag : tags) {
        tags_json.push_back(tag.toStdString());
    }
    return {{"id", id.toStdString()},
            {"name", name.toStdString()},
            {"publisher", publisher.toStdString()},
            {"category", category.toStdString()},
            {"why", why.toStdString()},
            {"tags", tags_json}};
}

PackageCatalog::PackageCatalog() : PackageCatalog(embedded()) {}

PackageCatalog::PackageCatalog(const QByteArray& json) {
    const auto doc =
        nlohmann::json::parse(json.constData(), json.constData() + json.size(), nullptr, false);
    if (!doc.is_object()) {
        return;
    }
    if (const auto it = doc.find("categories"); it != doc.end() && it->is_array()) {
        for (const auto& category : *it) {
            if (category.is_string()) {
                categories_ << QString::fromStdString(category.get<std::string>());
            }
        }
    }
    const auto it = doc.find("packages");
    if (it == doc.end() || !it->is_array()) {
        return;
    }
    for (const auto& entry : *it) {
        if (!entry.is_object()) {
            continue;
        }
        CatalogEntry out{text(entry, "id"),       text(entry, "name"), text(entry, "publisher"),
                         text(entry, "category"), text(entry, "why"),  {},
                         text(entry, "color"),    text(entry, "site")};
        if (const auto tags = entry.find("tags"); tags != entry.end() && tags->is_array()) {
            for (const auto& tag : *tags) {
                if (tag.is_string()) {
                    out.tags << QString::fromStdString(tag.get<std::string>());
                }
            }
        }
        out.site_logo = text(entry, "logo") == QLatin1String("site");
        if (out.color.isEmpty()) {
            out.color = color_for(out.id);
        }
        if (!out.id.isEmpty()) {
            entries_.push_back(std::move(out));
        }
    }
}

const CatalogEntry* PackageCatalog::find(const QString& id) const {
    for (const auto& entry : entries_) {
        if (entry.id.compare(id, Qt::CaseInsensitive) == 0) {
            return &entry;
        }
    }
    return nullptr;
}

QString PackageCatalog::category_of(const QString& word) const {
    for (const auto& category : categories_) {
        if (category.compare(word, Qt::CaseInsensitive) == 0 ||
            category.section(QLatin1Char(' '), 0, 0).compare(word, Qt::CaseInsensitive) == 0) {
            return category;
        }
    }
    return {};
}

QVector<CatalogEntry> PackageCatalog::search(const QString& query, const QString& category) const {
    const QString lowered = query.trimmed().toLower();
    QVector<CatalogEntry> out;
    for (const auto& entry : entries_) {
        if ((category.isEmpty() || entry.category == category) && entry.matches(lowered)) {
            out.push_back(entry);
        }
    }
    return out;
}

int PackageCatalog::count(const QString& category, const QString& query) const {
    return static_cast<int>(search(query, category).size());
}

QString PackageCatalog::monogram(const QString& name) {
    static const QRegularExpression split(QStringLiteral("[\\s.+\\-]+"));
    const QStringList words = name.split(split, Qt::SkipEmptyParts);
    if (words.size() > 1) {
        return QString(words[0][0]) + words[1][0];
    }
    QString plain = name;
    plain.remove(QRegularExpression(QStringLiteral("[^A-Za-z0-9]")));
    return plain.left(2);
}

QString PackageCatalog::color_for(const QString& id) {
    const auto hash = qHash(id.toLower());
    return QString::fromLatin1(kPalette[hash % kPalette.size()]);
}

QString PackageCatalog::color_of(const QString& id) const {
    const CatalogEntry* entry = find(id);
    return entry != nullptr ? entry->color : color_for(id);
}

}  // namespace lsw::host::services::pkg
