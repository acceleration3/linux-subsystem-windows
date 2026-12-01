#include "lsw/host/services/winget/logos.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QSaveFile>
#include <QTimer>
#include <QUrlQuery>
#include <nlohmann/json.hpp>

namespace lsw::host::services::winget {

namespace {

QString key_of(const QString& kind, const QString& what) {
    return QString::fromLatin1(QCryptographicHash::hash((kind + QLatin1Char(':') + what).toUtf8(),
                                                        QCryptographicHash::Sha1)
                                   .toHex());
}

bool write_file(const QString& path, const QByteArray& data) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}

// Marks a .none file this version wrote, before its status.
const QByteArray kNoneMark = QByteArrayLiteral("2 ");

bool is_image(const QByteArray& data) {
    return !data.isEmpty() && !QImage::fromData(data).isNull();
}

}  // namespace

PackageLogos::PackageLogos(QString cache_root, std::shared_ptr<WebFetcher> fetcher, QObject* parent)
    : QObject(parent), root_(std::move(cache_root)), fetcher_(std::move(fetcher)) {
    save_.setSingleShot(true);
    save_.setInterval(1000);
    connect(&save_, &QTimer::timeout, this, &PackageLogos::flush);
}

PackageLogos::~PackageLogos() {
    flush();
}

void PackageLogos::load_sources() {
    if (sources_loaded_) {
        return;
    }
    sources_loaded_ = true;
    QFile file(QDir(dir()).filePath(QStringLiteral("sources.json")));
    if (!file.open(QIODevice::ReadOnly)) {
        return;
    }
    const QByteArray data = file.readAll();
    const auto doc =
        nlohmann::json::parse(data.constData(), data.constData() + data.size(), nullptr, false);
    // Another layout, or a file cut short: start again; it is only a shortcut.
    if (!doc.is_object() || doc.value("version", 0) != kSourcesVersion) {
        return;
    }
    const auto packages = doc.find("packages");
    if (packages == doc.end() || !packages->is_object()) {
        return;
    }
    const auto text = [](const nlohmann::json& j, const char* key) {
        const auto it = j.find(key);
        return it != j.end() && it->is_string() ? QString::fromStdString(it->get<std::string>())
                                                : QString{};
    };
    for (auto it = packages->begin(); it != packages->end(); ++it) {
        if (!it.value().is_object()) {
            continue;
        }
        Source source{text(*it, "icon"), text(*it, "site"), text(*it, "rev")};
        const QUrl icon(source.icon_url);
        if (!source.icon_url.isEmpty() &&
            (!icon.isValid() || icon.scheme() != QLatin1String("https"))) {
            continue;
        }
        sources_.insert(QString::fromStdString(it.key()), std::move(source));
    }
}

std::optional<PackageLogos::Source> PackageLogos::source_of(const QString& id) {
    load_sources();
    const auto it = sources_.constFind(id.toLower());
    if (it == sources_.constEnd()) {
        return std::nullopt;
    }
    return *it;
}

bool PackageLogos::icon_shared(const QString& id, const QString& icon_url) {
    if (icon_url.isEmpty()) {
        return false;
    }
    load_sources();
    const QString publisher = id.section(QLatin1Char('.'), 0, 0).toLower();
    for (auto it = sources_.constBegin(); it != sources_.constEnd(); ++it) {
        if (it->icon_url == icon_url && it.key().section(QLatin1Char('.'), 0, 0) != publisher) {
            return true;
        }
    }
    return false;
}

void PackageLogos::remember(const QString& id, const Source& source) {
    load_sources();
    const QString key = id.toLower();
    if (const auto it = sources_.constFind(key);
        it != sources_.constEnd() && it->same_place(source) && it->revision == source.revision) {
        return;
    }
    sources_.insert(key, source);
    sources_dirty_ = true;
    save_.start();
}

void PackageLogos::flush() {
    save_.stop();
    if (!sources_dirty_) {
        return;
    }
    sources_dirty_ = false;
    nlohmann::json packages = nlohmann::json::object();
    for (auto it = sources_.cbegin(); it != sources_.cend(); ++it) {
        nlohmann::json one = {{"rev", it->revision.toStdString()}};
        if (!it->icon_url.isEmpty()) {
            one["icon"] = it->icon_url.toStdString();
        }
        if (!it->domain.isEmpty()) {
            one["site"] = it->domain.toStdString();
        }
        packages[it.key().toStdString()] = std::move(one);
    }
    const std::string text =
        nlohmann::json{{"version", kSourcesVersion}, {"packages", std::move(packages)}}.dump();
    write_file(QDir(dir()).filePath(QStringLiteral("sources.json")),
               QByteArray(text.data(), static_cast<qsizetype>(text.size())));
}

QString PackageLogos::dir() const {
    return QDir(root_).filePath(QStringLiteral("logos/v%1").arg(kLayout));
}

QString PackageLogos::favicon_url(const QString& domain) {
    QUrl url(QStringLiteral("https://www.google.com/s2/favicons"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("domain"), domain);
    query.addQueryItem(QStringLiteral("sz"), QString::number(kSize));
    url.setQuery(query);
    return url.toString();
}

void PackageLogos::fetch(const QString& icon_url, const QString& domain, Done done) {
    const bool site = third_party_ && !domain.isEmpty();
    if (icon_url.isEmpty() && !site) {
        QTimer::singleShot(0, this, [done] { done({}); });
        return;
    }
    if (icon_url.isEmpty()) {
        site_icon(domain, std::move(done));
        return;
    }
    // The manifest's icon first; a miss falls back to the site icon when that is allowed.
    from_source(key_of(QStringLiteral("icon"), icon_url), QUrl(icon_url),
                [this, site, domain, done](const QByteArray& image) {
                    if (!image.isEmpty() || !site) {
                        done(image);
                        return;
                    }
                    site_icon(domain, done);
                });
}

void PackageLogos::site_icon(const QString& domain, Done done) {
    // The favicon service knows some sites only by their www name (www.gigabyte.com).
    from_source(key_of(QStringLiteral("site"), domain), QUrl(favicon_url(domain)),
                [this, domain, done](const QByteArray& image) {
                    if (!image.isEmpty() || domain.startsWith(QLatin1String("www."))) {
                        done(image);
                        return;
                    }
                    const QString www = QStringLiteral("www.") + domain;
                    from_source(key_of(QStringLiteral("site"), www), QUrl(favicon_url(www)),
                                [this, domain, done](const QByteArray& again) {
                                    if (!again.isEmpty()) {
                                        done(again);
                                        return;
                                    }
                                    // The favicon service answers some sites only now and
                                    // then (epicgames.com): the site's own icon last.
                                    from_source(key_of(QStringLiteral("own"), domain),
                                                QUrl(QStringLiteral("https://%1/favicon.ico")
                                                         .arg(domain)),
                                                done);
                                });
                });
}

void PackageLogos::from_source(const QString& key, const QUrl& url, Done done) {
    const QString image_path = QDir(dir()).filePath(key + QStringLiteral(".img"));
    const QString none_path = QDir(dir()).filePath(key + QStringLiteral(".none"));
    QFile image(image_path);
    if (image.open(QIODevice::ReadOnly)) {
        const QByteArray data = image.readAll();
        if (is_image(data)) {
            QTimer::singleShot(0, this, [done, data] { done(data); });
            return;
        }
        image.close();
        QFile::remove(image_path);
    }
    const QFileInfo none(none_path);
    if (none.exists()) {
        QFile file(none_path);
        const QByteArray status = file.open(QIODevice::ReadOnly) ? file.read(16) : QByteArray{};
        if (none.lastModified().secsTo(QDateTime::currentDateTime()) < none_lasts(status).count()) {
            QTimer::singleShot(0, this, [done] { done({}); });
            return;
        }
    }
    auto& waiting = pending_[key];
    waiting.push_back(std::move(done));
    if (waiting.size() > 1) {
        return;
    }
    ask(key, url, 0);
}

std::chrono::seconds PackageLogos::none_lasts(const QByteArray& status) const {
    // Files earlier versions wrote (a bare status, believed for a week, before a 404 was asked
    // twice) are not believed at all: asked again.
    if (!status.startsWith(kNoneMark)) {
        return std::chrono::seconds{0};
    }
    const int code = status.mid(kNoneMark.size(), 3).toInt();
    if (code == 404 || code == 410) {
        return retry_not_found_;
    }
    if (code == 408 || code == 429 || code >= 500) {
        return retry_busy_;
    }
    return std::chrono::duration_cast<std::chrono::seconds>(retry_none_);
}

void PackageLogos::ask(const QString& key, const QUrl& url, int attempt) {
    const QString image_path = QDir(dir()).filePath(key + QStringLiteral(".img"));
    const QString none_path = QDir(dir()).filePath(key + QStringLiteral(".none"));
    fetcher_->get(url, {}, this,
                  [this, key, url, attempt, image_path,
                   none_path](const WebFetcher::Response& response) {
                      QByteArray data;
                      if (response.ok() && is_image(response.body)) {
                          data = response.body;
                          write_file(image_path, data);
                          QFile::remove(none_path);
                      } else if (response.status != 0) {
                          const int code = response.status;
                          // The favicon service answers 404 now and then when asked many at
                          // once: one more try a moment later before believing it.
                          if (attempt == 0 &&
                              (code == 404 || code == 408 || code == 429 || code >= 500)) {
                              QTimer::singleShot(retry_soon_, this,
                                                 [this, key, url] { ask(key, url, 1); });
                              return;
                          }
                          // An answer without an image: remember it for a while. No answer at
                          // all (no network) is asked again next time.
                          write_file(none_path, kNoneMark + QByteArray::number(code));
                      }
                      auto waiters = pending_.take(key);
                      for (auto& waiter : waiters) {
                          waiter(data);
                      }
                  });
}

QString PackageLogos::store_catalog_url(const QString& product_id) {
    QUrl url(QStringLiteral("https://displaycatalog.mp.microsoft.com/v7.0/products"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("bigIds"), product_id);
    query.addQueryItem(QStringLiteral("market"), QStringLiteral("US"));
    query.addQueryItem(QStringLiteral("languages"), QStringLiteral("en-us,neutral"));
    url.setQuery(query);
    return url.toString();
}

QString PackageLogos::store_logo_url(const QByteArray& catalog_json) {
    const auto doc = nlohmann::json::parse(catalog_json.constData(),
                                           catalog_json.constData() + catalog_json.size(), nullptr,
                                           false);
    if (!doc.is_object()) {
        return {};
    }
    const auto products = doc.find("Products");
    if (products == doc.end() || !products->is_array() || products->empty()) {
        return {};
    }
    // The smallest Logo (then Tile) at least kSize wide, else the largest there is.
    QString best;
    int best_width = 0;
    int best_rank = 99;
    const auto consider = [&](const nlohmann::json& image) {
        if (!image.is_object()) {
            return;
        }
        const std::string purpose = image.value("ImagePurpose", std::string{});
        const int rank = purpose == "Logo" ? 0 : purpose == "Tile" ? 1 : 99;
        if (rank == 99 || !image.contains("Uri") || !image["Uri"].is_string()) {
            return;
        }
        const int width = image.value("Width", 0);
        QString uri = QString::fromStdString(image["Uri"].get<std::string>());
        if (uri.startsWith(QLatin1String("//"))) {
            uri.prepend(QLatin1String("https:"));
        }
        if (!uri.startsWith(QLatin1String("https://"))) {
            return;
        }
        const bool fits = width >= kSize;
        const bool best_fits = best_width >= kSize;
        const bool better = best.isEmpty() || rank < best_rank ||
                            (rank == best_rank &&
                             ((fits && (!best_fits || width < best_width)) ||
                              (!fits && !best_fits && width > best_width)));
        if (better) {
            best = uri;
            best_width = width;
            best_rank = rank;
        }
    };
    for (const auto& localized : products->front().value("LocalizedProperties",
                                                         nlohmann::json::array())) {
        for (const auto& image : localized.value("Images", nlohmann::json::array())) {
            consider(image);
        }
    }
    return best;
}

void PackageLogos::store(const QString& product_id, Done done) {
    const QString key = key_of(QStringLiteral("store"), product_id);
    const QString image_path = QDir(dir()).filePath(key + QStringLiteral(".img"));
    QFile image(image_path);
    if (image.open(QIODevice::ReadOnly)) {
        const QByteArray data = image.readAll();
        if (is_image(data)) {
            QTimer::singleShot(0, this, [done, data] { done(data); });
            return;
        }
    }
    // The catalog names the image; the image is kept under the product's own key.
    fetcher_->get(QUrl(store_catalog_url(product_id)), {}, this,
                  [this, key, done](const WebFetcher::Response& response) {
                      const QString url =
                          response.ok() ? store_logo_url(response.body) : QString{};
                      if (url.isEmpty()) {
                          done({});
                          return;
                      }
                      from_source(key, QUrl(url), done);
                  });
}

}  // namespace lsw::host::services::winget
