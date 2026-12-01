#include "lsw/host/services/package_packs.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSaveFile>
#include <algorithm>
#include <nlohmann/json.hpp>
#include <utility>

namespace lsw::host::services::pkg {

namespace {

using nlohmann::json;

QString text(const json& body, const char* key) {
    const auto it = body.find(key);
    return it != body.end() && it->is_string() ? QString::fromStdString(it->get<std::string>())
                                               : QString{};
}

void fail(QString* error, const QString& why) {
    if (error != nullptr) {
        *error = why;
    }
}

QVector<Pack> load_starters() {
    QVector<Pack> out;
    QFile file(QStringLiteral(":/lsw/package-packs.json"));
    if (!file.open(QIODevice::ReadOnly)) {
        return out;
    }
    const QByteArray data = file.readAll();
    const auto doc = json::parse(data.constData(), data.constData() + data.size(), nullptr, false);
    if (!doc.is_object() || !doc.contains("packs") || !doc["packs"].is_array()) {
        return out;
    }
    for (const auto& entry : doc["packs"]) {
        if (auto pack = Pack::from_json(entry)) {
            pack->starter = true;
            out.push_back(std::move(*pack));
        }
    }
    return out;
}

std::optional<Pack> from_winget_export(const json& doc, const QString& name) {
    const auto sources = doc.find("Sources");
    if (sources == doc.end() || !sources->is_array()) {
        return std::nullopt;
    }
    Pack pack;
    pack.name = name;
    pack.description = QStringLiteral("Imported from a winget export.");
    for (const auto& source : *sources) {
        QString source_name;
        if (const auto details = source.find("SourceDetails");
            details != source.end() && details->is_object()) {
            source_name = text(*details, "Name");
        }
        const auto packages = source.find("Packages");
        if (packages == source.end() || !packages->is_array()) {
            continue;
        }
        for (const auto& entry : *packages) {
            const QString id = text(entry, "PackageIdentifier");
            if (id.isEmpty() || pack.contains(id)) {
                continue;
            }
            pack.packages.push_back(
                {id, text(entry, "Version"),
                 source_name == QLatin1String("winget") ? QString{} : source_name});
        }
    }
    return pack;
}

std::optional<Pack> from_id_lines(const QByteArray& data, const QString& name) {
    Pack pack;
    pack.name = name;
    pack.description = QStringLiteral("Imported from a list of package ids.");
    const QStringList lines = QString::fromUtf8(data).split(QLatin1Char('\n'));
    for (QString line : lines) {
        const qsizetype hash = line.indexOf(QLatin1Char('#'));
        if (hash >= 0) {
            line.truncate(hash);
        }
        line = line.trimmed();
        if (line.isEmpty()) {
            continue;
        }
        const auto ref =
            PackRef::parse(line.section(QRegularExpression(QStringLiteral("\\s+")), 0, 0));
        if (!ref) {
            return std::nullopt;
        }
        if (!pack.contains(ref->id)) {
            pack.packages.push_back(*ref);
        }
    }
    return pack;
}

}  // namespace

std::optional<PackRef> PackRef::parse(const QString& word) {
    static const QRegularExpression valid(QStringLiteral("^[^@\\s\"'#][^@\"']*$"));
    const QString trimmed = word.trimmed();
    const qsizetype at = trimmed.indexOf(QLatin1Char('@'));
    PackRef ref;
    ref.id = at < 0 ? trimmed : trimmed.left(at);
    ref.version = at < 0 ? QString{} : trimmed.mid(at + 1);
    if (!valid.match(ref.id).hasMatch() || (at >= 0 && ref.version.isEmpty())) {
        return std::nullopt;
    }
    return ref;
}

QString PackRef::word() const {
    return version.isEmpty() ? id : id + QLatin1Char('@') + version;
}

bool Pack::contains(const QString& id) const {
    return std::any_of(packages.begin(), packages.end(), [&](const PackRef& ref) {
        return ref.id.compare(id, Qt::CaseInsensitive) == 0;
    });
}

json Pack::to_json() const {
    json packages_json = json::array();
    for (const auto& ref : packages) {
        json entry = {{"id", ref.id.toStdString()}};
        if (!ref.version.isEmpty()) {
            entry["version"] = ref.version.toStdString();
        }
        if (!ref.source.isEmpty()) {
            entry["source"] = ref.source.toStdString();
        }
        packages_json.push_back(std::move(entry));
    }
    return {{"version", 1},
            {"name", name.toStdString()},
            {"description", description.toStdString()},
            {"packages", packages_json}};
}

std::optional<Pack> Pack::from_json(const json& body) {
    if (!body.is_object() || !body.contains("packages") || !body["packages"].is_array()) {
        return std::nullopt;
    }
    Pack pack;
    pack.name = text(body, "name");
    pack.description = text(body, "description");
    for (const auto& entry : body["packages"]) {
        PackRef ref;
        if (entry.is_string()) {
            const auto parsed = PackRef::parse(QString::fromStdString(entry.get<std::string>()));
            if (!parsed) {
                continue;
            }
            ref = *parsed;
        } else if (entry.is_object()) {
            ref = {text(entry, "id"), text(entry, "version"), text(entry, "source")};
        }
        if (!ref.id.isEmpty() && !pack.contains(ref.id)) {
            pack.packages.push_back(ref);
        }
    }
    return pack;
}

PackStore::PackStore(QString dir) : dir_(std::move(dir)), starters_(load_starters()) {}

QString PackStore::file_stem(const QString& name) {
    QString stem = name.trimmed().toLower();
    stem.replace(QRegularExpression(QStringLiteral("[^\\p{L}\\p{N}._-]+"),
                                    QRegularExpression::UseUnicodePropertiesOption),
                 QStringLiteral("-"));
    stem.remove(QRegularExpression(QStringLiteral("^[-.]+|-+$")));
    return stem.isEmpty() ? QStringLiteral("pack") : stem;
}

QString PackStore::path_of(const QString& name) const {
    for (const QFileInfo& info :
         QDir(dir_).entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
        QFile file(info.absoluteFilePath());
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QByteArray data = file.readAll();
        const auto doc =
            json::parse(data.constData(), data.constData() + data.size(), nullptr, false);
        const QString stored = doc.is_object() ? text(doc, "name") : QString{};
        if ((stored.isEmpty() ? info.completeBaseName() : stored)
                .compare(name, Qt::CaseInsensitive) == 0) {
            return info.absoluteFilePath();
        }
    }
    return {};
}

QVector<Pack> PackStore::user() const {
    QVector<Pack> out;
    for (const QFileInfo& info :
         QDir(dir_).entryInfoList({QStringLiteral("*.json")}, QDir::Files, QDir::Name)) {
        QFile file(info.absoluteFilePath());
        if (!file.open(QIODevice::ReadOnly)) {
            continue;
        }
        const QByteArray data = file.readAll();
        const auto doc =
            json::parse(data.constData(), data.constData() + data.size(), nullptr, false);
        if (auto pack = Pack::from_json(doc)) {
            if (pack->name.isEmpty()) {
                pack->name = info.completeBaseName();
            }
            out.push_back(std::move(*pack));
        }
    }
    return out;
}

QVector<Pack> PackStore::all() const {
    QVector<Pack> out = user();
    out += starters_;
    return out;
}

std::optional<Pack> PackStore::find(const QString& name) const {
    for (const auto& pack : all()) {
        if (pack.name.compare(name, Qt::CaseInsensitive) == 0) {
            return pack;
        }
    }
    return std::nullopt;
}

bool PackStore::save(const Pack& pack, QString* error) {
    if (pack.name.trimmed().isEmpty()) {
        fail(error, QStringLiteral("a pack needs a name"));
        return false;
    }
    for (const auto& starter : starters_) {
        if (starter.name.compare(pack.name, Qt::CaseInsensitive) == 0) {
            fail(error, QStringLiteral("%1 is a starter pack; save it under another name")
                            .arg(starter.name));
            return false;
        }
    }
    if (!QDir().mkpath(dir_)) {
        fail(error, QStringLiteral("could not create %1").arg(dir_));
        return false;
    }
    QString path = path_of(pack.name);
    if (path.isEmpty()) {
        const QString stem = file_stem(pack.name);
        path = QDir(dir_).filePath(stem + QStringLiteral(".json"));
        for (int n = 2; QFileInfo::exists(path); ++n) {
            path = QDir(dir_).filePath(QStringLiteral("%1-%2.json").arg(stem).arg(n));
        }
    }
    return write_file(pack, path, error);
}

bool PackStore::remove(const QString& name, QString* error) {
    const QString path = path_of(name);
    if (path.isEmpty()) {
        fail(error, QStringLiteral("no pack of yours is named %1").arg(name));
        return false;
    }
    if (!QFile::remove(path)) {
        fail(error, QStringLiteral("could not remove %1").arg(path));
        return false;
    }
    return true;
}

bool PackStore::rename(const QString& from, const QString& to, QString* error) {
    const QString path = path_of(from);
    if (path.isEmpty()) {
        fail(error, QStringLiteral("no pack of yours is named %1").arg(from));
        return false;
    }
    if (from.compare(to, Qt::CaseInsensitive) != 0 && find(to)) {
        fail(error, QStringLiteral("a pack named %1 exists already").arg(to));
        return false;
    }
    auto pack = find(from);
    if (!pack) {
        fail(error, QStringLiteral("could not read %1").arg(path));
        return false;
    }
    pack->name = to.trimmed();
    if (!QFile::remove(path)) {
        fail(error, QStringLiteral("could not replace %1").arg(path));
        return false;
    }
    return save(*pack, error);
}

std::optional<Pack> PackStore::parse_import(const QByteArray& data, const QString& fallback_name,
                                            QString* error) {
    const auto doc = json::parse(data.constData(), data.constData() + data.size(), nullptr, false);
    std::optional<Pack> pack;
    if (doc.is_object() && doc.contains("Sources")) {
        pack = from_winget_export(doc, fallback_name);
    } else if (doc.is_object() && doc.contains("packages")) {
        pack = Pack::from_json(doc);
        if (pack && pack->name.isEmpty()) {
            pack->name = fallback_name;
        }
    } else if (doc.is_discarded() || doc.is_string()) {
        pack = from_id_lines(data, fallback_name);
    }
    if (!pack) {
        fail(error, QStringLiteral("this is not an LSW pack, a winget export, or a list of "
                                   "package ids"));
        return std::nullopt;
    }
    if (pack->packages.isEmpty()) {
        fail(error, QStringLiteral("it names no package"));
        return std::nullopt;
    }
    return pack;
}

bool PackStore::write_file(const Pack& pack, const QString& path, QString* error) {
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        fail(error, QStringLiteral("could not write %1").arg(path));
        return false;
    }
    const std::string body = pack.to_json().dump(2) + "\n";
    file.write(body.data(), static_cast<qint64>(body.size()));
    if (!file.commit()) {
        fail(error, QStringLiteral("could not write %1").arg(path));
        return false;
    }
    return true;
}

}  // namespace lsw::host::services::pkg
