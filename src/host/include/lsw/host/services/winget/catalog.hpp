#pragma once

#include "lsw/host/services/winget/index.hpp"
#include "lsw/host/services/winget/manifest.hpp"
#include "lsw/host/services/winget/web_fetcher.hpp"

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QString>
#include <QVector>
#include <chrono>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <optional>

namespace lsw::host::services::winget {

// winget's catalog read on the host: the source index from cdn.winget.microsoft.com and the
// manifests of the packages one asks about, cached under <cache>/winget/v1:
//   source.json     {version, etag, last_modified, fetched_at} of the index
//   index.db        Public/index.db of source2.msix
//   packages/<id>/<hash8>/versions.yaml        the decoded versionData
//   packages/<id>/<hash8>/<sha256>.yaml        a manifest, named by its checked SHA-256
// The index is fetched again when it is older than a day (asking with its ETag and date, so an
// unchanged one costs nothing) and on refresh(). A file that does not read is fetched again.
class WingetCatalog : public QObject {
    Q_OBJECT
public:
    enum class State : std::uint8_t { Idle, Loading, Ready, Failed };

    static constexpr int kLayout = 1;

    template<typename T>
    struct Result {
        std::optional<T> value;
        QString error;
    };

    WingetCatalog(QString cache_root, std::shared_ptr<WebFetcher> fetcher,
                  QObject* parent = nullptr);
    ~WingetCatalog() override;

    [[nodiscard]] State state() const noexcept { return state_; }

    [[nodiscard]] const QString& error() const noexcept { return error_; }

    [[nodiscard]] std::shared_ptr<const Index> index() const { return index_; }

    // When the index on disk was last fetched or found unchanged.
    [[nodiscard]] QDateTime fetched_at() const noexcept { return fetched_at_; }

    [[nodiscard]] QString dir() const;

    void set_max_age(std::chrono::seconds age) { max_age_ = age; }

    // A short-lived process (the CLI) waits for a stale index's refresh instead of going on with
    // the old one and leaving the download to die with it.
    void set_wait_for_refresh(bool wait) { wait_for_refresh_ = wait; }

    // Loads the index (from disk, or the CDN when it is missing or a day old) unless it is
    // loaded, then calls then once it is Ready or Failed. A loaded index past its age is
    // refreshed behind the call, which goes on with the one it has.
    void ensure(std::function<void()> then);

    // Asks the CDN for a newer index now; then runs when that is done, Ready or Failed.
    void refresh(std::function<void()> then = {});

    using VersionsDone = std::function<void(const Result<QVector<VersionRef>>&)>;
    using ManifestDone = std::function<void(const Result<Manifest>&)>;

    void versions(const QString& id, VersionsDone done);
    // The manifest of version, or of the newest one when version is empty.
    void manifest(const QString& id, const QString& version, ManifestDone done);

    // A manifest this session already read, nullptr when none.
    [[nodiscard]] const Manifest* known_manifest(const QString& id) const;

    // Requests to the CDN at once. They share one HTTP/2 connection, so this is a bound on
    // what is outstanding, not on connections.
    static constexpr int kMaxInFlight = 32;

Q_SIGNALS:
    void changed();

private:
    struct SourceInfo {
        QString etag;
        QString last_modified;
        QDateTime fetched_at;
    };

    void load_from_disk(bool then_refresh);
    void fetch_index();
    void adopt(std::shared_ptr<const Index> index, const QString& error);
    void settle();
    [[nodiscard]] std::optional<SourceInfo> read_source() const;
    void write_source(const SourceInfo& info) const;
    [[nodiscard]] QString package_dir(const IndexEntry& entry) const;
    void get(const QUrl& url, WebFetcher::Done done);
    void pump();

    QString root_;
    std::shared_ptr<WebFetcher> fetcher_;
    State state_ = State::Idle;
    bool fetching_ = false;
    QString error_;
    std::shared_ptr<const Index> index_;
    QDateTime fetched_at_;
    std::chrono::seconds max_age_{std::chrono::hours(24)};
    bool wait_for_refresh_ = false;
    // refresh() found no index loaded: load the one on disk, then fetch whatever its age.
    bool refresh_after_load_ = false;
    std::vector<std::function<void()>> waiters_;
    QHash<QString, Manifest> manifests_;
    QHash<QString, std::vector<VersionsDone>> versions_pending_;
    std::deque<std::pair<QUrl, WebFetcher::Done>> queue_;
    int in_flight_ = 0;
};

}  // namespace lsw::host::services::winget
