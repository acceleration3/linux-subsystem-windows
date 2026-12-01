#pragma once

#include "lsw/host/link/event_subscription.hpp"
#include "lsw/host/services/package_catalog.hpp"
#include "lsw/host/services/package_packs.hpp"
#include "lsw/host/services/package_request.hpp"
#include "lsw/host/services/package_wire.hpp"
#include "lsw/host/services/winget/catalog.hpp"
#include "lsw/host/services/winget/logos.hpp"

#include <QDateTime>
#include <QLocale>
#include <QObject>
#include <QString>
#include <QVector>
#include <chrono>
#include <cstdint>
#include <functional>
#include <optional>

namespace lsw::host::link {
class AgentRpcClient;
struct AgentReply;
}  // namespace lsw::host::link

namespace lsw::host::config {
class ManagerSettings;
}

namespace lsw::host::services {

// Everything the Packages page and `lsw-manager pkg` do. Both front ends call these methods and
// only present what comes back; neither builds an RPC or reads a reply itself.
class PackagesService : public QObject {
    Q_OBJECT
public:
    // Unavailable: winget's catalog could not be read on this computer (no network and no
    // copy yet) and Windows could not stand in for it.
    enum class Failure : std::uint8_t {
        None,
        Offline,
        TooOld,
        NoMatch,
        Invalid,
        Agent,
        Unavailable
    };

    template<typename T>
    struct Reply {
        Failure failure = Failure::Offline;
        QString error;
        T value{};

        [[nodiscard]] bool ok() const noexcept { return failure == Failure::None; }
    };

    template<typename T>
    using Done = std::function<void(const Reply<T>&)>;

    struct SearchQuery {
        QString query;
        QString source;
        bool exact = false;
        int count = 50;
    };

    // A search over LSW's catalog, and with live set over all of winget too: what `lsw pkg
    // search`, the pkg_search tool and the page's "Search all of winget" ask. All of winget is
    // searched in its index on this computer; Windows answers for the msstore source, and for
    // winget when the index cannot be had.
    struct FindQuery {
        QString query;
        QString category;
        bool live = false;
        QString source;
        bool exact = false;
        int count = 50;
    };

    struct Found {
        QString id;
        QString name;
        QString publisher;
        QString category;
        QString version;
        QString source;
        bool from_catalog = true;

        [[nodiscard]] nlohmann::json to_json() const;
    };

    enum class Shown : std::uint8_t { Managed, All, Updates, Pinned, NotFromWinget };

    struct PackState {
        int total = 0;
        int installed = 0;
        QVector<pkg::PackRef> missing;
    };

    // Where winget's catalog and the logos are kept and how they are fetched. The defaults are
    // ~/.cache/lsw and the network; tests give a scratch folder and canned answers.
    struct HostCatalog {
        QString cache_root;
        std::shared_ptr<winget::WebFetcher> web;
    };

    enum class Sort : std::uint8_t { Name, Publisher, Released };

    // Browse: all of winget by category, tag, publisher or first letter, a page at a time.
    struct BrowseQuery {
        QString category;
        QString tag;
        QString publisher;
        QString letter;
        QString query;
        Sort sort = Sort::Name;
        int page = 1;
        int page_size = 60;
        bool variants = false;
    };

    struct BrowseRow {
        QString id;
        QString name;
        QString publisher;
        QString version;
        QStringList categories;
        QStringList tags;
        // From the manifest, only when this session has read it: there is no cheap date.
        QString release_date;
        QString short_description;
        // The package's own build when it heads a family ("en-US" for Mozilla Firefox), and
        // how many other builds (languages, installers) it has.
        QString build;
        int builds = 0;

        [[nodiscard]] nlohmann::json to_json() const;
    };

    struct BrowsePage {
        QVector<BrowseRow> rows;
        int total = 0;
        int page = 1;
        int pages = 0;
        QString title;

        [[nodiscard]] nlohmann::json to_json() const;
    };

    struct Count {
        QString key;
        QString name;
        int count = 0;

        [[nodiscard]] nlohmann::json to_json() const;
    };

    struct CatalogStatus {
        QString state;
        int packages = 0;
        QDateTime fetched_at;
        QString written_at;
        QString error;
        QString dir;
        bool third_party_logos = true;

        [[nodiscard]] nlohmann::json to_json() const;
    };

    // Sorting by release date reads every listed package's manifest, so it takes this many.
    static constexpr int kReleasedLimit = 200;

    PackagesService(link::AgentRpcClient& rpc, QString packs_dir, QObject* parent = nullptr);
    PackagesService(link::AgentRpcClient& rpc, QString packs_dir, HostCatalog host,
                    QObject* parent = nullptr);
    ~PackagesService() override;

    // Keeps the logos switch in the manager's settings (packages/third_party_logos).
    void use_settings(config::ManagerSettings* settings);

    void set_origin(const QString& origin) { origin_ = origin; }

    void set_user_name(const QString& name) { user_name_ = name; }

    [[nodiscard]] QString user_name() const;

    // prefetch reads the status, installed list and jobs at once, as the manager wants; the CLI
    // asks only for what its command needs.
    void set_online(bool online, bool prefetch = true);

    [[nodiscard]] bool online() const noexcept { return online_; }

    [[nodiscard]] const pkg::PackageCatalog& catalog() const noexcept { return catalog_; }

    [[nodiscard]] pkg::PackStore& packs() noexcept { return packs_; }

    [[nodiscard]] const pkg::PackStore& packs() const noexcept { return packs_; }

    [[nodiscard]] const pkg::Status& status() const noexcept { return status_; }

    [[nodiscard]] QDateTime status_checked_at() const noexcept { return status_at_; }

    [[nodiscard]] const QVector<pkg::Installed>& installed() const noexcept { return installed_; }

    [[nodiscard]] bool installed_loaded() const noexcept { return installed_at_.isValid(); }

    [[nodiscard]] QDateTime installed_checked_at() const noexcept { return installed_at_; }

    [[nodiscard]] const pkg::Installed* installed_entry(const QString& id) const;
    [[nodiscard]] int update_count() const;
    [[nodiscard]] int pinned_count() const;
    [[nodiscard]] int unmanaged_count() const;
    [[nodiscard]] int managed_count() const;
    [[nodiscard]] static bool lsw_own(const pkg::Installed& entry);

    [[nodiscard]] const QVector<pkg::Job>& jobs() const noexcept { return jobs_; }

    [[nodiscard]] const pkg::Job* job(const QString& id) const;
    [[nodiscard]] int running_jobs() const;

    [[nodiscard]] QVector<pkg::CatalogEntry> search_catalog(const QString& query,
                                                            const QString& category = {}) const;

    [[nodiscard]] const QVector<pkg::PackRef>& queue() const noexcept { return queue_; }

    [[nodiscard]] bool queued(const QString& id) const;
    void add_to_queue(const pkg::PackRef& ref);
    void remove_from_queue(const QString& id);
    void toggle_queued(const pkg::PackRef& ref);
    void clear_queue();
    void set_queue_scope(pkg::Scope scope);
    void set_queue_interactive(bool interactive);

    [[nodiscard]] pkg::Scope queue_scope() const noexcept { return queue_scope_; }

    [[nodiscard]] bool queue_interactive() const noexcept { return queue_interactive_; }

    [[nodiscard]] pkg::Request queue_request() const;

    [[nodiscard]] bool queue_waits_for_windows() const noexcept { return queue_waiting_; }

    void refresh_status(Done<pkg::Status> done = {});
    void refresh_sources(Done<pkg::Status> done = {});
    void search(const SearchQuery& query, Done<QVector<pkg::SearchHit>> done);
    void find(const FindQuery& query, Done<QVector<Found>> done);
    [[nodiscard]] static bool shows(const pkg::Installed& entry, Shown shown);
    [[nodiscard]] QVector<pkg::Installed> installed_shown(Shown shown,
                                                          const QString& filter = {}) const;
    [[nodiscard]] static nlohmann::json packs_json(const QVector<pkg::Pack>& packs);
    void show(const QString& id, const QString& source, bool versions, Done<pkg::Details> done);
    void refresh_installed(Done<QVector<pkg::Installed>> done = {});
    void refresh_jobs(Done<QVector<pkg::Job>> done = {});
    void fetch_job(const QString& id, Done<pkg::Job> done);
    void job_log(const QString& job, int item, qint64 offset, Done<pkg::LogChunk> done);

    void run(const pkg::Request& request, Done<QString> done);
    void run_queue(Done<QString> done = {});
    void cancel(const QString& job, std::optional<int> item, Done<bool> done = {});
    void retry(const QString& job, const QVector<int>& items, std::optional<pkg::Scope> scope,
               Done<QString> done = {});
    void bootstrap(Done<QString> done = {});
    void forget_job(const QString& job);

    [[nodiscard]] winget::WingetCatalog& winget() noexcept { return winget_; }

    [[nodiscard]] CatalogStatus catalog_status() const;
    // Reads winget's index (from the cache, or the CDN when it is a day old) and answers
    // its state; refresh asks the CDN now.
    void load_catalog(bool refresh, Done<CatalogStatus> done);
    void browse(const BrowseQuery& query, Done<BrowsePage> done);
    void categories(Done<QVector<Count>> done);
    // A package's Browse row as the index and the manifests read so far know it.
    [[nodiscard]] std::optional<BrowseRow> browse_row(const QString& id) const;
    void publishers(const QString& filter, int limit, Done<QVector<Count>> done);
    // The tags most used in a category (all of winget for none), most first: those written in
    // the UI's script, or with all_scripts every one.
    void tags(const QString& category, int limit, bool all_scripts, Done<QVector<Count>> done);
    void tags(const QString& category, int limit, Done<QVector<Count>> done) {
        tags(category, limit, false, std::move(done));
    }

    // The language the manager and lsw speak: English, until they are translated.
    [[nodiscard]] static QLocale ui_locale();
    // Whether a tag is written in the UI's script; others still map and still match a search.
    [[nodiscard]] static bool readable_tag(const QString& tag);
    // A build as people say it: "German (de)", "English (United States)", "MSIX", "64-bit".
    [[nodiscard]] static QString build_label(const QString& build);
    // The category key a word names (key, label or its first word), empty for none.
    [[nodiscard]] static QString category_key(const QString& word);

    // A package's logo as image bytes, empty when it has none: the manifest's own icon, else
    // its site's icon when third-party logos are on.
    void logo(const QString& id, const QString& source, Done<QByteArray> done);

    [[nodiscard]] bool third_party_logos() const noexcept { return logos_.third_party(); }

    void set_third_party_logos(bool allowed);

    [[nodiscard]] PackState pack_state(const pkg::Pack& pack) const;
    Reply<pkg::Pack> create_pack(const pkg::Pack& pack);
    Reply<pkg::Pack> add_to_pack(const QString& name, const QVector<pkg::PackRef>& refs);
    Reply<pkg::Pack> remove_from_pack(const QString& name, const QStringList& ids);
    Reply<pkg::Pack> rename_pack(const QString& from, const QString& to);
    // Replaces one of your packs with pack, renaming it when pack's name differs (the page's Edit).
    Reply<pkg::Pack> update_pack(const QString& name, const pkg::Pack& pack);
    Reply<pkg::Pack> describe_pack(const QString& name, const QString& description);
    Reply<bool> delete_pack(const QString& name);
    Reply<pkg::Pack> import_pack(const QString& path, const QString& name = {});
    Reply<QString> export_pack(const QString& name, const QString& path);
    Reply<pkg::Pack> save_queue_as_pack(const QString& name, const QString& description);
    void save_installed_as_pack(const QString& name, const QString& description,
                                Done<pkg::Pack> done);
    void apply_pack(const QString& name, pkg::Scope scope, bool interactive, Done<QString> done);

Q_SIGNALS:
    void online_changed(bool online);
    void status_changed();
    void installed_changed();
    void jobs_changed();
    void job_updated(const QString& job);
    void job_finished(const QString& job);
    void queue_changed();
    void packs_changed();
    void start_windows_requested();
    void catalog_changed();
    void logos_changed();
    // This session read a package's manifest (for its logo or its details).
    void manifest_read(const QString& id);

private:
    template<typename T>
    void finish(const Done<T>& done, Reply<T> reply);
    template<typename T>
    bool refuse_offline(const Done<T>& done, bool recheck = false);
    template<typename R>
    R failed(const link::AgentReply& reply);
    void call(const char* cmd, nlohmann::json params, std::chrono::milliseconds timeout,
              std::function<void(const link::AgentReply&)> handle);
    void start_ops(const QVector<pkg::Op>& ops, pkg::Scope scope, bool interactive,
                   Done<QString> done);
    void with_installed(std::function<void()> then);
    void merge_job(const pkg::Job& job);
    [[nodiscard]] QVector<pkg::Op> ops_for(const pkg::Request& request, QString* error,
                                           Failure* failure) const;
    void with_index(std::function<void(std::shared_ptr<const winget::Index>)> then);
    void search_windows(const SearchQuery& query, Done<QVector<pkg::SearchHit>> done);
    void show_windows(const QString& id, const QString& source, bool versions,
                      Done<pkg::Details> done);
    void fill_installed(pkg::Details& details) const;
    void add_builds(pkg::Details& details) const;
    [[nodiscard]] BrowseRow row_of(const winget::Index& index,
                                   const winget::IndexEntry& entry) const;
    [[nodiscard]] Reply<QVector<pkg::SearchHit>> index_search(const winget::Index& index,
                                                              const SearchQuery& query) const;

    link::AgentRpcClient& rpc_;
    std::shared_ptr<winget::WebFetcher> web_;
    winget::WingetCatalog winget_;
    winget::PackageLogos logos_;
    config::ManagerSettings* settings_ = nullptr;
    pkg::PackageCatalog catalog_;
    pkg::PackStore packs_;
    link::EventSubscription job_sub_;
    QString origin_ = QStringLiteral("manager");
    QString user_name_;
    bool online_ = false;
    pkg::Status status_;
    QDateTime status_at_;
    QVector<pkg::Installed> installed_;
    QDateTime installed_at_;
    bool installed_pending_ = false;
    QVector<std::function<void()>> installed_waiters_;
    QVector<pkg::Job> jobs_;
    QVector<pkg::PackRef> queue_;
    pkg::Scope queue_scope_ = pkg::Scope::Default;
    bool queue_interactive_ = false;
    bool queue_waiting_ = false;
};

}  // namespace lsw::host::services
