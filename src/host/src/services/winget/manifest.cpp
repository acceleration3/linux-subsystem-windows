#include "lsw/host/services/winget/manifest.hpp"

#include "lsw/host/services/winget/yaml_lite.hpp"

#include <QUrl>
#include <array>

namespace lsw::host::services::winget {

namespace {

using nlohmann::json;

QString text(const json& body, const char* key) {
    if (!body.is_object()) {
        return {};
    }
    const auto it = body.find(key);
    return it != body.end() && it->is_string() ? QString::fromStdString(it->get<std::string>())
                                               : QString{};
}

const json* list(const json& body, const char* key) {
    if (!body.is_object()) {
        return nullptr;
    }
    const auto it = body.find(key);
    return it != body.end() && it->is_array() ? &*it : nullptr;
}

void add_unique(QStringList& out, const QString& word) {
    if (!word.isEmpty() && !out.contains(word, Qt::CaseInsensitive)) {
        out << word;
    }
}

void add_dependencies(const json& holder, QStringList& out) {
    if (!holder.is_object()) {
        return;
    }
    const auto it = holder.find("Dependencies");
    if (it == holder.end() || !it->is_object()) {
        return;
    }
    if (const json* packages = list(*it, "PackageDependencies")) {
        for (const auto& entry : *packages) {
            add_unique(out, text(entry, "PackageIdentifier"));
        }
    }
}

constexpr std::array<const char*, 8> kCodeHosts{{"github.com", "gitlab.com", "sourceforge.net",
                                                 "codeberg.org", "bitbucket.org", "gitee.com",
                                                 "sr.ht", "launchpad.net"}};

// Where many publishers' installers are served from: their icon stands for none of them.
constexpr std::array<const char*, 22> kSharedDownloadHosts{
    {"githubusercontent.com", "cloudfront.net", "amazonaws.com", "azureedge.net",
     "akamaized.net", "akamaihd.net", "windows.net", "googleapis.com", "googleusercontent.com",
     "dropbox.com", "dropboxusercontent.com", "fosshub.com", "softonic.com", "b-cdn.net",
     "cdn77.org", "digitaloceanspaces.com", "backblazeb2.com", "r2.dev", "sharepoint.com",
     "1drv.com", "mediafire.com", "jsdelivr.net"}};

// The name a company registers, from a host: dl.razerzone.com is razerzone.com,
// download.example.co.uk is example.co.uk.
QString registrable(const QString& host) {
    const QStringList labels = host.split(QLatin1Char('.'), Qt::SkipEmptyParts);
    if (labels.size() < 2) {
        return {};
    }
    qsizetype keep = 2;
    static const QStringList kSecondLevel{QStringLiteral("co"),  QStringLiteral("com"),
                                          QStringLiteral("net"), QStringLiteral("org"),
                                          QStringLiteral("gov"), QStringLiteral("edu"),
                                          QStringLiteral("ac"),  QStringLiteral("ne"),
                                          QStringLiteral("or")};
    if (labels.size() >= 3 && labels.last().size() == 2 &&
        kSecondLevel.contains(labels.at(labels.size() - 2))) {
        keep = 3;
    }
    return labels.mid(labels.size() - keep).join(QLatin1Char('.'));
}

}  // namespace

std::optional<QVector<VersionRef>> parse_version_data(const QByteArray& yaml, QString* error) {
    QString why;
    const auto doc = parse_yaml(yaml, &why);
    if (!doc || !doc->is_object()) {
        if (error != nullptr) {
            *error = doc ? QStringLiteral("versionData is not a mapping") : why;
        }
        return std::nullopt;
    }
    const json* versions = list(*doc, "vD");
    if (versions == nullptr) {
        if (error != nullptr) {
            *error = QStringLiteral("versionData has no vD list");
        }
        return std::nullopt;
    }
    QVector<VersionRef> out;
    for (const auto& entry : *versions) {
        VersionRef ref{text(entry, "v"), text(entry, "rP"), text(entry, "s256H").toLower()};
        if (!ref.version.isEmpty() && !ref.path.isEmpty()) {
            out.push_back(std::move(ref));
        }
    }
    return out;
}

std::optional<Manifest> Manifest::from_yaml(const QByteArray& yaml, QString* error) {
    QString why;
    const auto doc = parse_yaml(yaml, &why);
    if (!doc || !doc->is_object()) {
        if (error != nullptr) {
            *error = doc ? QStringLiteral("the manifest is not a mapping") : why;
        }
        return std::nullopt;
    }
    const json& root = *doc;
    Manifest out;
    pkg::Details& d = out.details;
    d.id = text(root, "PackageIdentifier");
    if (d.id.isEmpty()) {
        if (error != nullptr) {
            *error = QStringLiteral("the manifest has no PackageIdentifier");
        }
        return std::nullopt;
    }
    d.origin = QStringLiteral("index");
    d.name = text(root, "PackageName");
    d.publisher = text(root, "Publisher");
    d.version = text(root, "PackageVersion");
    d.short_description = text(root, "ShortDescription");
    d.description = text(root, "Description");
    if (d.description.isEmpty()) {
        d.description = d.short_description;
    }
    d.license = text(root, "License");
    d.license_url = text(root, "LicenseUrl");
    out.package_url = text(root, "PackageUrl");
    out.support_url = text(root, "PublisherSupportUrl");
    d.homepage = out.package_url;
    d.publisher_url = text(root, "PublisherUrl");
    d.release_notes_url = text(root, "ReleaseNotesUrl");
    d.release_date = text(root, "ReleaseDate").left(10);
    d.moniker = text(root, "Moniker");
    if (const json* tags = list(root, "Tags")) {
        for (const auto& tag : *tags) {
            if (tag.is_string()) {
                add_unique(d.tags, QString::fromStdString(tag.get<std::string>()));
            }
        }
    }

    const QString root_type = text(root, "InstallerType");
    const QString root_scope = text(root, "Scope");
    const QString root_elevation = text(root, "ElevationRequirement");
    QStringList types;
    QStringList dependencies;
    add_dependencies(root, dependencies);
    bool elevation = root_elevation == QLatin1String("elevationRequired");
    if (const json* installers = list(root, "Installers")) {
        for (const auto& installer : *installers) {
            const QString type = text(installer, "InstallerType");
            add_unique(out.installer_urls, text(installer, "InstallerUrl"));
            add_unique(types, type.isEmpty() ? root_type : type);
            add_unique(d.architectures, text(installer, "Architecture"));
            const QString scope = text(installer, "Scope");
            add_unique(d.scopes, scope.isEmpty() ? root_scope : scope);
            elevation = elevation || text(installer, "ElevationRequirement") ==
                                         QLatin1String("elevationRequired");
            add_dependencies(installer, dependencies);
        }
    }
    if (types.isEmpty()) {
        add_unique(types, root_type);
    }
    add_unique(d.scopes, root_scope);
    d.installer_type = types.join(QStringLiteral(", "));
    if (elevation) {
        d.requires_elevation = true;
    }
    for (const auto& dependency : dependencies) {
        d.dependencies.push_back({dependency, false});
    }

    if (const json* icons = list(root, "Icons")) {
        for (const auto& icon : *icons) {
            const QString url = text(icon, "IconUrl");
            if (url.startsWith(QLatin1String("https://")) &&
                (out.icon_url.isEmpty() ||
                 text(icon, "IconFileType").compare(QLatin1String("png"), Qt::CaseInsensitive) ==
                     0)) {
                out.icon_url = url;
            }
        }
    }
    return out;
}

QString logo_domain_of(const QString& url) {
    const QUrl parsed(url.trimmed());
    if (!parsed.isValid() ||
        (parsed.scheme() != QLatin1String("https") && parsed.scheme() != QLatin1String("http"))) {
        return {};
    }
    QString host = parsed.host().toLower();
    if (host.startsWith(QLatin1String("www."))) {
        host.remove(0, 4);
    }
    if (host.isEmpty() || !host.contains(QLatin1Char('.'))) {
        return {};
    }
    for (const char* code_host : kCodeHosts) {
        const QLatin1String shared(code_host);
        if (host == shared || host.endsWith(QLatin1Char('.') + QString(shared))) {
            return {};
        }
    }
    return host;
}

QString Manifest::installer_domain() const {
    for (const QString& url : installer_urls) {
        const QString host = logo_domain_of(url);
        if (host.isEmpty()) {
            continue;
        }
        const QString name = registrable(host);
        const bool shared = std::any_of(kSharedDownloadHosts.begin(), kSharedDownloadHosts.end(),
                                        [&](const char* h) { return name == QLatin1String(h); });
        if (!name.isEmpty() && !shared && logo_domain_of(QStringLiteral("https://") + name) == name) {
            return name;
        }
    }
    return {};
}

QString Manifest::logo_domain() const {
    for (const QString* url : {&package_url, &details.publisher_url, &support_url}) {
        if (QString domain = logo_domain_of(*url); !domain.isEmpty()) {
            return domain;
        }
    }
    return {};
}

}  // namespace lsw::host::services::winget
