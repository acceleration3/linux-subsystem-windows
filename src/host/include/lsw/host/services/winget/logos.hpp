#pragma once

#include "lsw/host/services/winget/web_fetcher.hpp"

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QString>
#include <chrono>
#include <functional>
#include <memory>
#include <vector>

namespace lsw::host::services::winget {

// Package logos, cached under <cache>/logos/v1 as <key>.img, or <key>.none for a source that had
// none (asked again after a week). Two sources, tried in order:
//   - the icon a manifest names on cdn.winget.microsoft.com, the same CDN as the catalog;
//   - the site icon of the package's homepage from Google's favicon service, which tells Google
//     the site, so third_party turns it off.
// LSW ships no icons. Store apps' and installed apps' own icons may later come from Windows:
// PackagesService::logo is where such a source would go.
class PackageLogos : public QObject {
    Q_OBJECT
public:
    static constexpr int kLayout = 1;
    static constexpr int kSize = 64;

    using Done = std::function<void(const QByteArray& image)>;

    PackageLogos(QString cache_root, std::shared_ptr<WebFetcher> fetcher,
                 QObject* parent = nullptr);

    [[nodiscard]] bool third_party() const noexcept { return third_party_; }

    void set_third_party(bool allowed) { third_party_ = allowed; }

    [[nodiscard]] QString dir() const;

    // The logo from icon_url, else from domain's site icon (when third_party), else empty.
    void fetch(const QString& icon_url, const QString& domain, Done done);

    [[nodiscard]] static QString favicon_url(const QString& domain);

private:
    void from_source(const QString& key, const QUrl& url, Done done);

    QString root_;
    std::shared_ptr<WebFetcher> fetcher_;
    bool third_party_ = true;
    std::chrono::hours retry_none_{24 * 7};
    QHash<QString, std::vector<Done>> pending_;
};

}  // namespace lsw::host::services::winget
