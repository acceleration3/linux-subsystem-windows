#pragma once

#include "lsw/host/services/package_wire.hpp"

#include <QByteArray>
#include <QString>
#include <QVector>
#include <optional>

namespace lsw::host::services::winget {

// One version a package's versionData lists: its version, the manifest's path on the CDN and the
// manifest's SHA-256 (lower-case hex).
struct VersionRef {
    QString version;
    QString path;
    QString sha256;
};

// versionData.mszyml, decoded: `sV: 1.0` and `vD: [{v, rP, s256H}]`, newest first as winget
// writes it. Empty when it is not that.
[[nodiscard]] std::optional<QVector<VersionRef>> parse_version_data(const QByteArray& yaml,
                                                                    QString* error = nullptr);

// A merged manifest (ManifestType: merged), the default locale's fields: what Details shows,
// with the installer fields gathered from the root and from each installer.
struct Manifest {
    pkg::Details details;
    QString package_url;
    QString support_url;
    QStringList installer_urls;
    QString icon_url;

    [[nodiscard]] static std::optional<Manifest> from_yaml(const QByteArray& yaml,
                                                           QString* error = nullptr);

    // The site whose icon stands for the package: PackageUrl's host, else PublisherUrl's, else
    // PublisherSupportUrl's, never
    // a code host such as github.com whose icon would stand for thousands of packages.
    [[nodiscard]] QString logo_domain() const;
    // For a manifest that names no site: the company domain its installers download from
    // (ardownload3.adobe.com is adobe.com), never a shared host or CDN.
    [[nodiscard]] QString installer_domain() const;
};

// The domain of url for a logo lookup, empty for none or a shared code host.
[[nodiscard]] QString logo_domain_of(const QString& url);

}  // namespace lsw::host::services::winget
