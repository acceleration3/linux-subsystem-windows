#pragma once

#include "lsw/host/services/winget/web_fetcher.hpp"

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QString>
#include <QTimer>
#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace lsw::host::services::winget {

// Package logos, cached under <cache>/logos/v1 as <key>.img, or <key>.none for a source that had
// none (asked again after a week). Where each package's logo comes from (its manifest's icon url
// and its site, or neither) is kept in sources.json, so a later session asks for every logo at
// once instead of reading each package's versions and manifest first. Two sources, tried in
// order:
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

    // Where a package's logo comes from: both empty for a package that has none.
    struct Source {
        QString icon_url;
        QString domain;
        // What it was read from (the package's versionData hash in winget's index): another
        // one means the manifest changed since, and the source may have.
        QString revision;

        [[nodiscard]] bool same_place(const Source& other) const {
            return icon_url == other.icon_url && domain == other.domain;
        }
    };

    PackageLogos(QString cache_root, std::shared_ptr<WebFetcher> fetcher,
                 QObject* parent = nullptr);
    ~PackageLogos() override;

    [[nodiscard]] bool third_party() const noexcept { return third_party_; }

    void set_third_party(bool allowed) { third_party_ = allowed; }

    [[nodiscard]] QString dir() const;

    // The logo from icon_url, else from domain's site icon (when third_party), else empty.
    void fetch(const QString& icon_url, const QString& domain, Done done);

    [[nodiscard]] static QString favicon_url(const QString& domain);

    // The source last read for a package, from this session or sources.json.
    [[nodiscard]] std::optional<Source> source_of(const QString& id);
    // Keeps it, written to sources.json shortly after (and when this goes away).
    void remember(const QString& id, const Source& source);
    // Writes sources.json now when it changed.
    void flush();

    static constexpr int kSourcesVersion = 1;

private:
    void from_source(const QString& key, const QUrl& url, Done done);
    void ask(const QString& key, const QUrl& url, int attempt);
    void site_icon(const QString& domain, Done done);
    // How long an answer without an image is believed: a 404 from the favicon service also
    // comes when it is busy, so it is asked again within hours, not days.
    [[nodiscard]] std::chrono::seconds none_lasts(const QByteArray& status) const;
    void load_sources();

    QString root_;
    std::shared_ptr<WebFetcher> fetcher_;
    bool third_party_ = true;
    std::chrono::hours retry_none_{24 * 7};
    std::chrono::seconds retry_not_found_{6 * 3600};
    std::chrono::seconds retry_busy_{15 * 60};
    std::chrono::milliseconds retry_soon_{1500};
    QHash<QString, std::vector<Done>> pending_;
    QHash<QString, Source> sources_;
    bool sources_loaded_ = false;
    bool sources_dirty_ = false;
    QTimer save_;
};

}  // namespace lsw::host::services::winget
