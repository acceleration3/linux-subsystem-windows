#include "lsw/host/services/winget/catalog.hpp"

#include "lsw/base/log.hpp"
#include "lsw/host/platform/zip_extractor.hpp"
#include "lsw/host/services/winget/mszip.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QPointer>
#include <QSaveFile>
#include <QTimer>
#include <QtConcurrent/QtConcurrentRun>
#include <nlohmann/json.hpp>
#include <utility>

namespace lsw::host::services::winget {

namespace {

using nlohmann::json;

constexpr const char* kCdn = "https://cdn.winget.microsoft.com/cache/";
constexpr std::chrono::minutes kRetryAfterFailure{5};

QString sha256_of(const QByteArray& data) {
    return QString::fromLatin1(QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex());
}

bool write_file(const QString& path, const QByteArray& data) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    return file.open(QIODevice::WriteOnly) && file.write(data) == data.size() && file.commit();
}

std::optional<QByteArray> read_file(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return std::nullopt;
    }
    return file.readAll();
}

// An id or a CDN path that would climb out of the cache, or is not what winget writes.
bool unsafe_id(const QString& id) {
    return id.isEmpty() || id.contains(QLatin1Char('/')) || id.contains(QLatin1Char('\\')) ||
           id.startsWith(QLatin1Char('.')) || id.contains(QLatin1String(".."));
}

bool unsafe_path(const QString& path) {
    return !path.startsWith(QLatin1String("manifests/")) || path.contains(QLatin1String("..")) ||
           path.contains(QLatin1Char('\\')) || path.contains(QLatin1Char('?')) ||
           path.contains(QLatin1Char('#'));
}

struct Extracted {
    std::shared_ptr<const Index> index;
    QString error;
};

// Writes the package to dir, takes Public/index.db out of it, reads it and puts it in place.
Extracted install_package(const QString& dir, const QByteArray& msix) {
    const QString work = QDir(dir).filePath(QStringLiteral("download.tmp"));
    QDir(work).removeRecursively();
    QDir().mkpath(work);
    const QString package = QDir(work).filePath(QStringLiteral("source2.msix"));
    Extracted out;
    if (!write_file(package, msix)) {
        out.error = QStringLiteral("could not write %1").arg(package);
        return out;
    }
    const QString unpacked = QDir(work).filePath(QStringLiteral("unpacked"));
    QString why;
    if (!platform::ZipExtractor::extract(package, unpacked, why)) {
        out.error = QStringLiteral("winget's source package does not unpack: %1").arg(why);
        QDir(work).removeRecursively();
        return out;
    }
    const QString db = QDir(unpacked).filePath(QStringLiteral("Public/index.db"));
    out.index = Index::load(db, &out.error);
    if (out.index) {
        const QString target = QDir(dir).filePath(QStringLiteral("index.db"));
        QFile::remove(target);
        if (!QFile::rename(db, target)) {
            out.error = QStringLiteral("could not put the index at %1").arg(target);
            out.index.reset();
        }
    }
    QDir(work).removeRecursively();
    return out;
}

}  // namespace

WingetCatalog::WingetCatalog(QString cache_root, std::shared_ptr<WebFetcher> fetcher,
                             QObject* parent)
    : QObject(parent), root_(std::move(cache_root)), fetcher_(std::move(fetcher)) {}

WingetCatalog::~WingetCatalog() = default;

QString WingetCatalog::dir() const {
    return QDir(root_).filePath(QStringLiteral("winget/v%1").arg(kLayout));
}

std::optional<WingetCatalog::SourceInfo> WingetCatalog::read_source() const {
    const auto data = read_file(QDir(dir()).filePath(QStringLiteral("source.json")));
    if (!data) {
        return std::nullopt;
    }
    const auto doc =
        json::parse(data->constData(), data->constData() + data->size(), nullptr, false);
    if (!doc.is_object() || doc.value("version", 0) != 1) {
        return std::nullopt;
    }
    SourceInfo info;
    info.etag = QString::fromStdString(doc.value("etag", std::string{}));
    info.last_modified = QString::fromStdString(doc.value("last_modified", std::string{}));
    info.fetched_at = QDateTime::fromString(
        QString::fromStdString(doc.value("fetched_at", std::string{})), Qt::ISODate);
    if (!info.fetched_at.isValid()) {
        return std::nullopt;
    }
    return info;
}

void WingetCatalog::write_source(const SourceInfo& info) const {
    const json doc{{"version", 1},
                   {"etag", info.etag.toStdString()},
                   {"last_modified", info.last_modified.toStdString()},
                   {"fetched_at", info.fetched_at.toUTC().toString(Qt::ISODate).toStdString()}};
    const std::string text = doc.dump(2);
    write_file(QDir(dir()).filePath(QStringLiteral("source.json")),
               QByteArray(text.data(), static_cast<qsizetype>(text.size())));
}

void WingetCatalog::ensure(std::function<void()> then) {
    const auto later = [this](std::function<void()> fn) {
        if (fn) {
            QTimer::singleShot(0, this, std::move(fn));
        }
    };
    switch (state_) {
    case State::Ready:
        if (!fetching_ &&
            (!fetched_at_.isValid() || fetched_at_.secsTo(QDateTime::currentDateTimeUtc()) >
                                           static_cast<qint64>(max_age_.count()))) {
            fetch_index();
        }
        later(std::move(then));
        return;
    case State::Loading:
        if (then) {
            waiters_.push_back(std::move(then));
        }
        return;
    case State::Failed:
        if (fetched_at_.isValid() &&
            fetched_at_.secsTo(QDateTime::currentDateTimeUtc()) <
                std::chrono::duration_cast<std::chrono::seconds>(kRetryAfterFailure).count()) {
            later(std::move(then));
            return;
        }
        break;
    case State::Idle:
        break;
    }
    if (then) {
        waiters_.push_back(std::move(then));
    }
    state_ = State::Loading;
    load_from_disk(true);
}

void WingetCatalog::refresh(std::function<void()> then) {
    if (then) {
        waiters_.push_back(std::move(then));
    }
    if (!index_ && state_ != State::Loading) {
        // The copy on disk first: a refresh that fails (no network) keeps it instead of
        // leaving nothing.
        state_ = State::Loading;
        refresh_after_load_ = true;
        load_from_disk(true);
        return;
    }
    if (state_ != State::Ready) {
        state_ = State::Loading;
    }
    if (!fetching_) {
        fetch_index();
    }
}

void WingetCatalog::load_from_disk(bool then_refresh) {
    const QString db = QDir(dir()).filePath(QStringLiteral("index.db"));
    const auto info = read_source();
    if (!QFileInfo(db).isFile() || !info) {
        fetch_index();
        return;
    }
    auto* watcher = new QFutureWatcher<Extracted>(this);
    connect(watcher, &QFutureWatcher<Extracted>::finished, this,
            [this, watcher, info = *info, then_refresh] {
                const Extracted result = watcher->result();
                watcher->deleteLater();
                const bool forced = std::exchange(refresh_after_load_, false);
                if (!result.index) {
                    LSW_WARN("packages: the cached winget index does not read ({}); fetching it "
                             "again",
                             result.error.toStdString());
                    QFile::remove(QDir(dir()).filePath(QStringLiteral("index.db")));
                    QFile::remove(QDir(dir()).filePath(QStringLiteral("source.json")));
                    fetch_index();
                    return;
                }
                fetched_at_ = info.fetched_at;
                const bool stale = forced || fetched_at_.secsTo(QDateTime::currentDateTimeUtc()) >
                                                 static_cast<qint64>(max_age_.count());
                if (then_refresh && stale && (wait_for_refresh_ || forced) && !fetching_) {
                    // Kept for a failed or 304 answer; the waiters run when the fetch ends.
                    index_ = result.index;
                    fetch_index();
                    return;
                }
                adopt(result.index, {});
                if (then_refresh && stale && !fetching_) {
                    fetch_index();
                }
            });
    watcher->setFuture(QtConcurrent::run([db] {
        Extracted out;
        out.index = Index::load(db, &out.error);
        return out;
    }));
}

void WingetCatalog::fetch_index() {
    fetching_ = true;
    WebFetcher::Headers headers;
    const auto info = read_source();
    const bool have = QFileInfo(QDir(dir()).filePath(QStringLiteral("index.db"))).isFile();
    if (info && have) {
        if (!info->etag.isEmpty()) {
            headers.insert("If-None-Match", info->etag.toUtf8());
        }
        if (!info->last_modified.isEmpty()) {
            headers.insert("If-Modified-Since", info->last_modified.toUtf8());
        }
    }
    fetcher_->get(
        QUrl(QString::fromLatin1(kCdn) + QStringLiteral("source2.msix")), headers, this,
        [this, info](const WebFetcher::Response& response) {
            if (response.status == 304 && info) {
                error_.clear();
                SourceInfo fresh = *info;
                fresh.fetched_at = QDateTime::currentDateTimeUtc();
                write_source(fresh);
                fetched_at_ = fresh.fetched_at;
                fetching_ = false;
                if (!index_) {
                    load_from_disk(false);
                    return;
                }
                settle();
                return;
            }
            if (!response.ok()) {
                const QString why =
                    response.status == 0
                        ? QStringLiteral("cdn.winget.microsoft.com did not answer: %1")
                              .arg(response.error.isEmpty() ? QStringLiteral("no network")
                                                            : response.error)
                        : QStringLiteral("cdn.winget.microsoft.com answered %1")
                              .arg(response.status);
                LSW_WARN("packages: winget's index was not fetched: {}", why.toStdString());
                fetching_ = false;
                // With an index in hand it stays Ready; the error says the refresh failed.
                error_ = why;
                if (!index_) {
                    fetched_at_ = QDateTime::currentDateTimeUtc();
                }
                settle();
                return;
            }
            SourceInfo fresh;
            fresh.etag = QString::fromUtf8(response.headers.value("etag"));
            fresh.last_modified = QString::fromUtf8(response.headers.value("last-modified"));
            fresh.fetched_at = QDateTime::currentDateTimeUtc();
            auto* watcher = new QFutureWatcher<Extracted>(this);
            connect(watcher, &QFutureWatcher<Extracted>::finished, this, [this, watcher, fresh] {
                const Extracted result = watcher->result();
                watcher->deleteLater();
                fetching_ = false;
                if (!result.index) {
                    LSW_WARN("packages: the fetched winget index does not read: {}",
                             result.error.toStdString());
                    if (!index_) {
                        error_ = result.error;
                        fetched_at_ = QDateTime::currentDateTimeUtc();
                    }
                    settle();
                    return;
                }
                write_source(fresh);
                fetched_at_ = fresh.fetched_at;
                adopt(result.index, {});
            });
            QDir().mkpath(dir());
            watcher->setFuture(QtConcurrent::run(
                [dir = dir(), body = response.body] { return install_package(dir, body); }));
        });
}

void WingetCatalog::adopt(std::shared_ptr<const Index> index, const QString& error) {
    index_ = std::move(index);
    error_ = error;
    manifests_.clear();
    LSW_INFO("packages: winget's index on this computer lists {} packages", index_->size());
    settle();
}

void WingetCatalog::settle() {
    if (!fetching_ || index_) {
        state_ = index_ ? State::Ready : State::Failed;
    }
    Q_EMIT changed();
    if (state_ == State::Loading) {
        return;
    }
    auto waiters = std::exchange(waiters_, {});
    for (auto& waiter : waiters) {
        waiter();
    }
}

QString WingetCatalog::package_dir(const IndexEntry& entry) const {
    return QDir(dir()).filePath(QStringLiteral("packages/%1/%2").arg(entry.id, entry.hash8));
}

void WingetCatalog::get(const QUrl& url, WebFetcher::Done done) {
    queue_.emplace_back(url, std::move(done));
    pump();
}

void WingetCatalog::pump() {
    while (in_flight_ < kMaxInFlight && !queue_.empty()) {
        auto [url, done] = std::move(queue_.front());
        queue_.pop_front();
        ++in_flight_;
        fetcher_->get(url, {}, this,
                      [this, done = std::move(done)](const WebFetcher::Response& response) {
                          --in_flight_;
                          done(response);
                          pump();
                      });
    }
}

void WingetCatalog::versions(const QString& id, VersionsDone done) {
    using R = Result<QVector<VersionRef>>;
    const auto fail = [this, done](const QString& why) {
        QTimer::singleShot(0, this, [done, why] { done(R{std::nullopt, why}); });
    };
    const IndexEntry* entry = index_ ? index_->find(id) : nullptr;
    if (entry == nullptr || unsafe_id(entry->id)) {
        fail(QStringLiteral("winget's index has no %1").arg(id));
        return;
    }
    const QString folder = package_dir(*entry);
    const QString file = QDir(folder).filePath(QStringLiteral("versions.yaml"));
    if (const auto cached = read_file(file)) {
        if (auto parsed = parse_version_data(*cached); parsed && !parsed->isEmpty()) {
            QTimer::singleShot(0, this, [done, parsed = *parsed] { done(R{parsed, {}}); });
            return;
        }
        QFile::remove(file);
    }
    const QString key = entry->id.toLower();
    auto& pending = versions_pending_[key];
    pending.push_back(std::move(done));
    if (pending.size() > 1) {
        return;
    }
    const QString pid = entry->id;
    const QString hash8 = entry->hash8;
    get(QUrl(QString::fromLatin1(kCdn) +
             QStringLiteral("packages/%1/%2/versionData.mszyml").arg(pid, hash8)),
        [this, key, folder, file](const WebFetcher::Response& response) {
            R result;
            if (!response.ok()) {
                result.error = response.status == 0
                                   ? QStringLiteral("cdn.winget.microsoft.com did not answer")
                                   : QStringLiteral("cdn.winget.microsoft.com answered %1")
                                         .arg(response.status);
            } else if (const auto yaml = mszip_decode(response.body); !yaml) {
                result.error = QStringLiteral("the package's versionData does not decompress");
            } else if (auto parsed = parse_version_data(*yaml, &result.error);
                       !parsed || parsed->isEmpty()) {
                if (result.error.isEmpty()) {
                    result.error = QStringLiteral("the package's versionData lists no version");
                }
            } else {
                result.value = *parsed;
                // Older hashes of this package are older versionData: drop them.
                QDir parent = QFileInfo(folder).dir();
                for (const QString& old : parent.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
                    if (old != QFileInfo(folder).fileName()) {
                        QDir(parent.filePath(old)).removeRecursively();
                    }
                }
                write_file(file, *yaml);
            }
            auto waiting = versions_pending_.take(key);
            for (auto& waiter : waiting) {
                waiter(result);
            }
        });
}

void WingetCatalog::manifest(const QString& id, const QString& version, ManifestDone done) {
    using R = Result<Manifest>;
    const IndexEntry* entry = index_ ? index_->find(id) : nullptr;
    if (entry == nullptr) {
        QTimer::singleShot(0, this, [done, id] {
            done(R{std::nullopt, QStringLiteral("winget's index has no %1").arg(id)});
        });
        return;
    }
    const QString wanted = version.isEmpty() ? entry->version : version;
    if (const auto it = manifests_.constFind(entry->id.toLower());
        it != manifests_.constEnd() && it->details.version == wanted) {
        QTimer::singleShot(0, this, [done, manifest = *it] { done(R{manifest, {}}); });
        return;
    }
    const QString folder = package_dir(*entry);
    const bool latest = wanted == entry->version;
    const QString key = entry->id.toLower();
    versions(id, [this, done, wanted, folder, latest, key,
                  explicit_version = !version.isEmpty()](const Result<QVector<VersionRef>>& list) {
        if (!list.value) {
            done(R{std::nullopt, list.error});
            return;
        }
        const VersionRef* ref = nullptr;
        for (const auto& candidate : *list.value) {
            if (candidate.version == wanted) {
                ref = &candidate;
                break;
            }
        }
        if (ref == nullptr && !explicit_version) {
            ref = &list.value->front();
        }
        if (ref == nullptr) {
            done(R{std::nullopt, QStringLiteral("winget has no version %1").arg(wanted)});
            return;
        }
        if (unsafe_path(ref->path) || ref->sha256.size() != 64) {
            done(R{std::nullopt, QStringLiteral("the package's versionData is not what winget "
                                                "writes")});
            return;
        }
        const QString file = QDir(folder).filePath(ref->sha256 + QStringLiteral(".yaml"));
        const auto finish = [this, done, latest, key](const QByteArray& yaml) {
            R result;
            if (auto parsed = Manifest::from_yaml(yaml, &result.error)) {
                if (latest) {
                    manifests_.insert(key, *parsed);
                }
                result.value = std::move(*parsed);
            }
            done(result);
        };
        if (const auto cached = read_file(file); cached && sha256_of(*cached) == ref->sha256) {
            finish(*cached);
            return;
        }
        QFile::remove(file);
        const QString sha = ref->sha256;
        get(QUrl(QString::fromLatin1(kCdn) + ref->path), [done, file, sha, finish](
                                                             const WebFetcher::Response& response) {
            if (!response.ok()) {
                done(R{std::nullopt, response.status == 0
                                         ? QStringLiteral("cdn.winget.microsoft.com did not answer")
                                         : QStringLiteral("cdn.winget.microsoft.com answered %1")
                                               .arg(response.status)});
                return;
            }
            if (sha256_of(response.body) != sha) {
                done(R{std::nullopt, QStringLiteral("the manifest's SHA-256 does not match "
                                                    "winget's index")});
                return;
            }
            write_file(file, response.body);
            finish(response.body);
        });
    });
}

const Manifest* WingetCatalog::known_manifest(const QString& id) const {
    const auto it = manifests_.constFind(id.toLower());
    return it == manifests_.constEnd() ? nullptr : &*it;
}

}  // namespace lsw::host::services::winget
