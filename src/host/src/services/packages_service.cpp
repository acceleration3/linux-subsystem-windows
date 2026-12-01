#include "lsw/host/services/packages_service.hpp"

#include "lsw/base/log.hpp"
#include "lsw/host/config/manager_settings.hpp"
#include "lsw/host/link/agent_reply.hpp"
#include "lsw/host/link/agent_rpc_client.hpp"
#include "lsw/linkproto/commands.hpp"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QSet>
#include <QStandardPaths>
#include <QTimer>
#include <algorithm>
#include <nlohmann/json.hpp>
#include <utility>

namespace lsw::host::services {

namespace {

// A Microsoft Store product id (9NKSQGP7F2NH, XP89DCGQ3K6VLD): 12 or 14 capital letters and
// digits, starting with 9 or X. winget ids always have a dot.
bool looks_like_store_id(const QString& id) {
    if ((id.size() != 12 && id.size() != 14) || (id.front() != QLatin1Char('9') &&
                                                 id.front() != QLatin1Char('X'))) {
        return false;
    }
    return std::all_of(id.begin(), id.end(), [](QChar c) {
        return (c >= QLatin1Char('A') && c <= QLatin1Char('Z')) ||
               (c >= QLatin1Char('0') && c <= QLatin1Char('9'));
    });
}

using nlohmann::json;
using namespace std::chrono_literals;

constexpr std::chrono::milliseconds kQuickTimeout{15s};
constexpr std::chrono::milliseconds kWingetTimeout{120s};

constexpr const char* kOfflineText = "Windows is off or its agent does not answer";

QString offline_text() {
    return QString::fromLatin1(kOfflineText);
}

QString agent_error(const link::AgentReply& reply) {
    return reply.error.empty() ? QStringLiteral("the agent gave no reason")
                               : QString::fromStdString(reply.error);
}

bool unknown_command(const link::AgentReply& reply) {
    return reply.error.find("unknown command") != std::string::npos;
}

bool same_id(const QString& a, const QString& b) {
    return a.compare(b, Qt::CaseInsensitive) == 0;
}

std::shared_ptr<winget::WebFetcher> web_or_network(std::shared_ptr<winget::WebFetcher> web) {
    return web ? std::move(web) : std::make_shared<winget::NetworkFetcher>();
}

QString cache_or_default(const QString& root) {
    return !root.isEmpty()
               ? root
               : QDir(QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation))
                     .filePath(QStringLiteral("lsw"));
}

QString unavailable_text(const winget::WingetCatalog& catalog) {
    return QStringLiteral("winget's catalog is not on this computer yet and could not be fetched "
                          "(%1); start Windows to ask winget there")
        .arg(catalog.error().isEmpty() ? QStringLiteral("no network") : catalog.error());
}

}  // namespace

PackagesService::PackagesService(link::AgentRpcClient& rpc, QString packs_dir, QObject* parent)
    : PackagesService(rpc, std::move(packs_dir), HostCatalog{}, parent) {}

PackagesService::PackagesService(link::AgentRpcClient& rpc, QString packs_dir, HostCatalog host,
                                 QObject* parent)
    : QObject(parent), rpc_(rpc), web_(web_or_network(std::move(host.web))),
      winget_(cache_or_default(host.cache_root), web_),
      logos_(cache_or_default(host.cache_root), web_), packs_(std::move(packs_dir)) {
    connect(&winget_, &winget::WingetCatalog::changed, this, &PackagesService::catalog_changed);
    QPointer<PackagesService> self(this);
    job_sub_ = rpc_.subscribe(linkproto::topic::kPkgJob, [self](const json& frame) {
        auto job = pkg::Job::from_event(frame);
        if (!job || self.isNull()) {
            return;
        }
        QMetaObject::invokeMethod(
            self.data(),
            [self, job = std::move(*job)] {
                if (!self.isNull()) {
                    self->merge_job(job);
                }
            },
            Qt::QueuedConnection);
    });
}

PackagesService::~PackagesService() {
    job_sub_.reset();
}

QString PackagesService::user_name() const {
    return user_name_.isEmpty() ? QStringLiteral("you") : user_name_;
}

void PackagesService::set_online(bool online, bool prefetch) {
    if (online_ == online) {
        return;
    }
    online_ = online;
    if (!online && status_.known) {
        status_ = {};
        Q_EMIT status_changed();
    }
    Q_EMIT online_changed(online);
    if (!online || !prefetch) {
        return;
    }
    refresh_status([this](const Reply<pkg::Status>& reply) {
        if (!reply.ok() || !reply.value.available) {
            return;
        }
        refresh_installed();
        refresh_jobs();
        if (queue_waiting_) {
            queue_waiting_ = false;
            run_queue();
        }
    });
}

template<typename T>
void PackagesService::finish(const Done<T>& done, Reply<T> reply) {
    if (!done) {
        return;
    }
    QTimer::singleShot(0, this, [done, reply = std::move(reply)] { done(reply); });
}

template<typename T>
bool PackagesService::refuse_offline(const Done<T>& done, bool recheck) {
    if (!online_ || !rpc_.has_target()) {
        finish(done, Reply<T>{Failure::Offline, offline_text(), {}});
        return true;
    }
    if (status_.too_old && !recheck) {
        finish(done, Reply<T>{Failure::TooOld, QString::fromLatin1(pkg::Status::kTooOld), {}});
        return true;
    }
    return false;
}

template<typename R>
R PackagesService::failed(const link::AgentReply& reply) {
    if (!unknown_command(reply)) {
        return R{Failure::Agent, agent_error(reply), {}};
    }
    if (!status_.too_old) {
        LSW_WARN("packages: the agent in Windows has no {}; it predates Packages", reply.error);
        status_ = pkg::Status::too_old_agent();
        status_at_ = QDateTime::currentDateTime();
        Q_EMIT status_changed();
    }
    return R{Failure::TooOld, QString::fromLatin1(pkg::Status::kTooOld), {}};
}

void PackagesService::call(const char* cmd, json params, std::chrono::milliseconds timeout,
                           std::function<void(const link::AgentReply&)> handle) {
    rpc_.request_async(cmd, std::move(params), this, std::move(handle), timeout);
}

const pkg::Installed* PackagesService::installed_entry(const QString& id) const {
    for (const auto& entry : installed_) {
        if (same_id(entry.id, id)) {
            return &entry;
        }
    }
    return nullptr;
}

int PackagesService::update_count() const {
    return static_cast<int>(std::count_if(installed_.begin(), installed_.end(),
                                          [](const pkg::Installed& e) { return e.has_update(); }));
}

int PackagesService::pinned_count() const {
    return static_cast<int>(std::count_if(installed_.begin(), installed_.end(),
                                          [](const pkg::Installed& e) { return e.pin.pinned; }));
}

int PackagesService::unmanaged_count() const {
    return static_cast<int>(std::count_if(installed_.begin(), installed_.end(),
                                          [](const pkg::Installed& e) { return !e.managed; }));
}

int PackagesService::managed_count() const {
    return static_cast<int>(installed_.size()) - unmanaged_count();
}

bool PackagesService::lsw_own(const pkg::Installed& entry) {
    const QString hay = (entry.name + QLatin1Char(' ') + entry.id).toLower();
    return hay.contains(QLatin1String("lsw")) || hay.contains(QLatin1String("accel-virt")) ||
           hay.contains(QLatin1String("avgpu"));
}

const pkg::Job* PackagesService::job(const QString& id) const {
    for (const auto& entry : jobs_) {
        if (entry.id == id) {
            return &entry;
        }
    }
    return nullptr;
}

int PackagesService::running_jobs() const {
    return static_cast<int>(
        std::count_if(jobs_.begin(), jobs_.end(), [](const pkg::Job& j) { return j.running(); }));
}

QVector<pkg::CatalogEntry> PackagesService::search_catalog(const QString& query,
                                                           const QString& category) const {
    return catalog_.search(query, category);
}

bool PackagesService::queued(const QString& id) const {
    return std::any_of(queue_.begin(), queue_.end(),
                       [&](const pkg::PackRef& ref) { return same_id(ref.id, id); });
}

void PackagesService::add_to_queue(const pkg::PackRef& ref) {
    if (queued(ref.id)) {
        for (auto& entry : queue_) {
            if (same_id(entry.id, ref.id) && entry.version != ref.version) {
                entry.version = ref.version;
                Q_EMIT queue_changed();
            }
        }
        return;
    }
    queue_.push_back(ref);
    Q_EMIT queue_changed();
}

void PackagesService::remove_from_queue(const QString& id) {
    const auto before = queue_.size();
    queue_.erase(std::remove_if(queue_.begin(), queue_.end(),
                                [&](const pkg::PackRef& ref) { return same_id(ref.id, id); }),
                 queue_.end());
    if (queue_.size() != before) {
        Q_EMIT queue_changed();
    }
}

void PackagesService::toggle_queued(const pkg::PackRef& ref) {
    if (queued(ref.id)) {
        remove_from_queue(ref.id);
    } else {
        add_to_queue(ref);
    }
}

void PackagesService::clear_queue() {
    if (queue_.isEmpty() && !queue_waiting_) {
        return;
    }
    queue_.clear();
    queue_waiting_ = false;
    Q_EMIT queue_changed();
}

void PackagesService::set_queue_scope(pkg::Scope scope) {
    if (queue_scope_ != scope) {
        queue_scope_ = scope;
        Q_EMIT queue_changed();
    }
}

void PackagesService::set_queue_interactive(bool interactive) {
    if (queue_interactive_ != interactive) {
        queue_interactive_ = interactive;
        Q_EMIT queue_changed();
    }
}

pkg::Request PackagesService::queue_request() const {
    pkg::Request request;
    request.verb = pkg::Request::Verb::Install;
    request.refs = queue_;
    request.scope = queue_scope_;
    request.interactive = queue_interactive_;
    return request;
}

void PackagesService::refresh_status(Done<pkg::Status> done) {
    if (refuse_offline(done, true)) {
        return;
    }
    call(linkproto::cmd::kPkgStatus, json::object(), kWingetTimeout,
         [this, done](const link::AgentReply& reply) {
             if (!reply.ok) {
                 finish(done, failed<Reply<pkg::Status>>(reply));
                 return;
             }
             status_ = pkg::Status::from_json(reply.body);
             status_at_ = QDateTime::currentDateTime();
             Q_EMIT status_changed();
             finish(done, Reply<pkg::Status>{Failure::None, {}, status_});
         });
}

void PackagesService::refresh_sources(Done<pkg::Status> done) {
    // winget's index on this computer refreshes too, Windows on or off.
    winget_.refresh();
    if (refuse_offline(done, true)) {
        return;
    }
    call(linkproto::cmd::kPkgStatus, json{{"refresh", true}}, kWingetTimeout,
         [this, done](const link::AgentReply& reply) {
             if (!reply.ok) {
                 finish(done, failed<Reply<pkg::Status>>(reply));
                 return;
             }
             status_ = pkg::Status::from_json(reply.body);
             status_at_ = QDateTime::currentDateTime();
             Q_EMIT status_changed();
             finish(done, Reply<pkg::Status>{Failure::None, {}, status_});
         });
}

void PackagesService::search(const SearchQuery& query, Done<QVector<pkg::SearchHit>> done) {
    if (query.source == QLatin1String("msstore")) {
        search_windows(query, std::move(done));
        return;
    }
    with_index([this, query, done](const std::shared_ptr<const winget::Index>& index) {
        if (index) {
            finish(done, index_search(*index, query));
            return;
        }
        search_windows(query, done);
    });
}

void PackagesService::search_windows(const SearchQuery& query, Done<QVector<pkg::SearchHit>> done) {
    if (refuse_offline(done)) {
        return;
    }
    json params = {{"query", query.query.toStdString()}, {"count", query.count}};
    if (!query.source.isEmpty()) {
        params["source"] = query.source.toStdString();
    }
    if (query.exact) {
        params["exact"] = true;
    }
    call(linkproto::cmd::kPkgSearch, std::move(params), kWingetTimeout,
         [this, done](const link::AgentReply& reply) {
             using R = Reply<QVector<pkg::SearchHit>>;
             if (!reply.ok) {
                 finish(done, failed<R>(reply));
                 return;
             }
             QVector<pkg::SearchHit> hits;
             if (const auto it = reply.body.find("results");
                 it != reply.body.end() && it->is_array()) {
                 for (const auto& entry : *it) {
                     hits.push_back(pkg::SearchHit::from_json(entry));
                 }
             }
             finish(done,
                    R{hits.isEmpty() ? Failure::NoMatch : Failure::None,
                      hits.isEmpty() ? QStringLiteral("winget found nothing") : QString{}, hits});
         });
}

nlohmann::json PackagesService::Found::to_json() const {
    return {{"id", id.toStdString()},
            {"name", name.toStdString()},
            {"publisher", publisher.toStdString()},
            {"category", category.toStdString()},
            {"version", version.toStdString()},
            {"source", source.toStdString()},
            {"from", from_catalog ? "catalog" : "winget"}};
}

void PackagesService::find(const FindQuery& query, Done<QVector<Found>> done) {
    QVector<Found> found;
    for (const auto& entry : catalog_.search(query.query, query.category)) {
        found.push_back({entry.id,
                         entry.name,
                         entry.publisher,
                         entry.category,
                         {},
                         QStringLiteral("winget"),
                         true});
    }
    if (!query.live) {
        const bool none = found.isEmpty();
        finish(done,
               Reply<QVector<Found>>{
                   none ? Failure::NoMatch : Failure::None,
                   none ? QStringLiteral("nothing in LSW's catalog matches %1").arg(query.query)
                        : QString{},
                   found});
        return;
    }
    search({query.query, query.source, query.exact, query.count},
           [this, found, done](const Reply<QVector<pkg::SearchHit>>& reply) mutable {
               if (!reply.ok() && reply.failure != Failure::NoMatch) {
                   if (done) {
                       done(Reply<QVector<Found>>{reply.failure, reply.error, {}});
                   }
                   return;
               }
               for (const auto& hit : reply.value) {
                   const auto known = std::find_if(found.begin(), found.end(), [&](const Found& f) {
                       return same_id(f.id, hit.id);
                   });
                   if (known != found.end()) {
                       known->version = hit.version;
                       continue;
                   }
                   const pkg::CatalogEntry* entry = catalog_.find(hit.id);
                   const auto index = winget_.index();
                   const winget::IndexEntry* indexed = index ? index->find(hit.id) : nullptr;
                   found.push_back({hit.id, hit.name,
                                    indexed != nullptr ? indexed->publisher : QString{},
                                    entry != nullptr ? entry->category : QString{}, hit.version,
                                    hit.source, false});
               }
               const bool none = found.isEmpty();
               if (done) {
                   done(Reply<QVector<Found>>{
                       none ? Failure::NoMatch : Failure::None,
                       none ? QStringLiteral("winget found nothing") : QString{}, found});
               }
           });
}

bool PackagesService::shows(const pkg::Installed& entry, Shown shown) {
    switch (shown) {
    case Shown::Managed:
        return entry.managed;
    case Shown::All:
        return true;
    case Shown::Updates:
        return entry.has_update();
    case Shown::Pinned:
        return entry.pin.pinned;
    case Shown::NotFromWinget:
        return !entry.managed;
    }
    return true;
}

QVector<pkg::Installed> PackagesService::installed_shown(Shown shown, const QString& filter) const {
    const QString needle = filter.trimmed();
    QVector<pkg::Installed> out;
    for (const auto& entry : installed_) {
        if (shows(entry, shown) &&
            (needle.isEmpty() || entry.name.contains(needle, Qt::CaseInsensitive) ||
             entry.id.contains(needle, Qt::CaseInsensitive))) {
            out.push_back(entry);
        }
    }
    return out;
}

nlohmann::json PackagesService::packs_json(const QVector<pkg::Pack>& packs) {
    json out = json::array();
    for (const auto& pack : packs) {
        json row = pack.to_json();
        row.erase("version");
        out.push_back(std::move(row));
    }
    return out;
}

void PackagesService::show(const QString& id, const QString& source, bool versions,
                           Done<pkg::Details> done) {
    if (source == QLatin1String("msstore")) {
        show_windows(id, source, versions, std::move(done));
        return;
    }
    with_index(
        [this, id, source, versions, done](const std::shared_ptr<const winget::Index>& index) {
            if (!index || index->find(id) == nullptr) {
                if (index && !online_) {
                    // Only Windows could still know it, from the Microsoft Store.
                    finish(done, Reply<pkg::Details>{
                                     Failure::Offline,
                                     QStringLiteral("winget's index on this computer has no %1, "
                                                    "and Windows, which also searches the "
                                                    "Microsoft Store, is off")
                                         .arg(id),
                                     {}});
                    return;
                }
                show_windows(id, source, versions, done);
                return;
            }
            winget_.manifest(id, {},
                             [this, id, source, versions,
                              done](const winget::WingetCatalog::Result<winget::Manifest>& got) {
                                 if (!got.value) {
                                     LSW_WARN("packages: {}'s manifest: {}", id.toStdString(),
                                              got.error.toStdString());
                                     if (online_) {
                                         show_windows(id, source, versions, done);
                                     } else if (done) {
                                         // Windows may still answer: the CLI starts it and asks
                                         // again.
                                         done(Reply<pkg::Details>{Failure::Offline, got.error, {}});
                                     }
                                     return;
                                 }
                                 auto details = std::make_shared<pkg::Details>(got.value->details);
                                 add_builds(*details);
                                 const auto answer = [this, details, done] {
                                     fill_installed(*details);
                                     if (done) {
                                         done(Reply<pkg::Details>{Failure::None, {}, *details});
                                     }
                                 };
                                 const auto then = [this, details, versions, id, answer] {
                                     if (!versions) {
                                         answer();
                                         return;
                                     }
                                     winget_.versions(id, [details, answer](const auto& list) {
                                         if (list.value) {
                                             for (const auto& ref : *list.value) {
                                                 details->versions << ref.version;
                                             }
                                         }
                                         answer();
                                     });
                                 };
                                 // Installed and pinned come from Windows when it runs; with it off
                                 // they stay unknown.
                                 if (online_ && !status_.too_old &&
                                     (!status_.known || status_.available)) {
                                     with_installed(then);
                                 } else {
                                     then();
                                 }
                             });
        });
}

void PackagesService::show_windows(const QString& id, const QString& source, bool versions,
                                   Done<pkg::Details> done) {
    if (refuse_offline(done)) {
        return;
    }
    json params = {{"id", id.toStdString()}};
    if (!source.isEmpty()) {
        params["source"] = source.toStdString();
    }
    if (versions) {
        params["versions"] = true;
    }
    call(linkproto::cmd::kPkgShow, std::move(params), kWingetTimeout,
         [this, done, id](const link::AgentReply& reply) {
             if (!reply.ok) {
                 const QString why = agent_error(reply);
                 const bool missing =
                     why.contains(QLatin1String("not found"), Qt::CaseInsensitive) ||
                     why.contains(QLatin1String("no package"), Qt::CaseInsensitive);
                 finish(done, Reply<pkg::Details>{
                                  missing ? Failure::NoMatch : Failure::Agent,
                                  missing ? QStringLiteral("winget knows no %1").arg(id) : why,
                                  {}});
                 return;
             }
             finish(done,
                    Reply<pkg::Details>{Failure::None, {}, pkg::Details::from_json(reply.body)});
         });
}

void PackagesService::refresh_installed(Done<QVector<pkg::Installed>> done) {
    if (refuse_offline(done)) {
        return;
    }
    installed_pending_ = true;
    call(linkproto::cmd::kPkgList, json{{"all", true}}, kWingetTimeout,
         [this, done](const link::AgentReply& reply) {
             installed_pending_ = false;
             auto waiters = std::exchange(installed_waiters_, {});
             if (!reply.ok) {
                 finish(done, failed<Reply<QVector<pkg::Installed>>>(reply));
                 for (const auto& waiter : waiters) {
                     waiter();
                 }
                 return;
             }
             QVector<pkg::Installed> list;
             if (const auto it = reply.body.find("packages");
                 it != reply.body.end() && it->is_array()) {
                 for (const auto& entry : *it) {
                     list.push_back(pkg::Installed::from_json(entry));
                 }
             }
             std::sort(list.begin(), list.end(),
                       [](const pkg::Installed& a, const pkg::Installed& b) {
                           return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
                       });
             installed_ = list;
             installed_at_ = QDateTime::currentDateTime();
             Q_EMIT installed_changed();
             finish(done, Reply<QVector<pkg::Installed>>{Failure::None, {}, installed_});
             for (const auto& waiter : waiters) {
                 waiter();
             }
         });
}

void PackagesService::with_installed(std::function<void()> then) {
    if (installed_loaded() && !installed_pending_) {
        then();
        return;
    }
    installed_waiters_.push_back(std::move(then));
    if (!installed_pending_) {
        refresh_installed();
    }
}

void PackagesService::refresh_jobs(Done<QVector<pkg::Job>> done) {
    if (refuse_offline(done)) {
        return;
    }
    call(linkproto::cmd::kPkgJobs, json::object(), kQuickTimeout,
         [this, done](const link::AgentReply& reply) {
             if (!reply.ok) {
                 finish(done, failed<Reply<QVector<pkg::Job>>>(reply));
                 return;
             }
             QVector<pkg::Job> list;
             if (const auto it = reply.body.find("jobs");
                 it != reply.body.end() && it->is_array()) {
                 for (const auto& entry : *it) {
                     list.push_back(pkg::Job::from_json(entry));
                 }
             }
             for (const auto& job : list) {
                 merge_job(job);
             }
             finish(done, Reply<QVector<pkg::Job>>{Failure::None, {}, jobs_});
         });
}

void PackagesService::fetch_job(const QString& id, Done<pkg::Job> done) {
    if (refuse_offline(done)) {
        return;
    }
    call(linkproto::cmd::kPkgJobs, json{{"job", id.toStdString()}}, kQuickTimeout,
         [this, done, id](const link::AgentReply& reply) {
             if (!reply.ok) {
                 finish(done, failed<Reply<pkg::Job>>(reply));
                 return;
             }
             const auto it = reply.body.find("jobs");
             if (it == reply.body.end() || !it->is_array() || it->empty()) {
                 finish(done, Reply<pkg::Job>{Failure::NoMatch,
                                              QStringLiteral("Windows has no job %1").arg(id),
                                              {}});
                 return;
             }
             const pkg::Job job = pkg::Job::from_json(it->front());
             merge_job(job);
             finish(done, Reply<pkg::Job>{Failure::None, {}, job});
         });
}

void PackagesService::job_log(const QString& job, int item, qint64 offset,
                              Done<pkg::LogChunk> done) {
    if (refuse_offline(done)) {
        return;
    }
    call(linkproto::cmd::kPkgJobLog,
         json{{"job", job.toStdString()}, {"item", item}, {"offset", offset}}, kQuickTimeout,
         [this, done](const link::AgentReply& reply) {
             if (!reply.ok) {
                 finish(done, failed<Reply<pkg::LogChunk>>(reply));
                 return;
             }
             finish(done,
                    Reply<pkg::LogChunk>{Failure::None, {}, pkg::LogChunk::from_json(reply.body)});
         });
}

QVector<pkg::Op> PackagesService::ops_for(const pkg::Request& request, QString* error,
                                          Failure* failure) const {
    using Verb = pkg::Request::Verb;
    QVector<pkg::Op> ops;
    if (request.verb == Verb::Upgrade && request.all) {
        if (update_count() == 0) {
            *failure = Failure::NoMatch;
            *error = QStringLiteral("nothing has an update");
            return {};
        }
        ops.push_back({pkg::Action::Upgrade, QStringLiteral("*"), {}, {}});
        return ops;
    }
    QStringList absent;
    for (const auto& ref : request.refs) {
        const pkg::Installed* have = installed_entry(ref.id);
        pkg::Op op{pkg::Action::Install, ref.id, ref.version, ref.source};
        if (request.verb == Verb::Install) {
            if (have != nullptr && have->has_update() && ref.version.isEmpty()) {
                op.action = pkg::Action::Upgrade;
                op.scope = have->scope;
            }
        } else if (request.verb == Verb::Upgrade) {
            if (have == nullptr) {
                absent << ref.id;
                continue;
            }
            op.action = pkg::Action::Upgrade;
            op.scope = have->scope;
        } else {
            if (have == nullptr) {
                absent << ref.id;
                continue;
            }
            if (lsw_own(*have)) {
                *failure = Failure::Invalid;
                *error = QStringLiteral("%1 is part of LSW; LSW keeps it current").arg(have->name);
                return {};
            }
            op.action = pkg::Action::Uninstall;
            op.id = have->id;
            op.version.clear();
            op.scope = have->scope;
        }
        ops.push_back(op);
    }
    if (!absent.isEmpty()) {
        *failure = Failure::NoMatch;
        *error = QStringLiteral("%1 %2 not installed in Windows")
                     .arg(absent.join(QStringLiteral(", ")),
                          absent.size() == 1 ? QStringLiteral("is") : QStringLiteral("are"));
        return {};
    }
    return ops;
}

void PackagesService::run(const pkg::Request& request, Done<QString> done) {
    using Verb = pkg::Request::Verb;
    if (refuse_offline(done)) {
        return;
    }
    if (request.refs.isEmpty() && !request.all) {
        finish(done, Reply<QString>{Failure::Invalid, QStringLiteral("name a package"), {}});
        return;
    }
    if (request.verb == Verb::Pin || request.verb == Verb::Unpin) {
        const pkg::PackRef ref = request.refs.first();
        json params = {{"id", ref.id.toStdString()}};
        if (request.verb == Verb::Unpin) {
            params["remove"] = true;
        } else if (!ref.version.isEmpty()) {
            params["version"] = ref.version.toStdString();
        }
        call(linkproto::cmd::kPkgPin, std::move(params), kWingetTimeout,
             [this, done](const link::AgentReply& reply) {
                 if (!reply.ok) {
                     finish(done, failed<Reply<QString>>(reply));
                     return;
                 }
                 refresh_installed();
                 finish(done, Reply<QString>{Failure::None, {}, {}});
             });
        return;
    }
    with_installed([this, request, done] {
        QString error;
        Failure failure = Failure::None;
        const QVector<pkg::Op> ops = ops_for(request, &error, &failure);
        if (ops.isEmpty()) {
            finish(done, Reply<QString>{
                             failure == Failure::None ? Failure::Invalid : failure, error, {}});
            return;
        }
        start_ops(ops, request.scope, request.interactive, done);
    });
}

void PackagesService::start_ops(const QVector<pkg::Op>& ops, pkg::Scope scope, bool interactive,
                                Done<QString> done) {
    json ops_json = json::array();
    for (const auto& op : ops) {
        ops_json.push_back(op.to_json());
    }
    json params = {{"ops", ops_json}, {"origin", origin_.toStdString()}};
    if (scope != pkg::Scope::Default) {
        params["scope"] = pkg::scope_word(scope).toStdString();
    }
    if (interactive) {
        params["interactive"] = true;
    }
    call(linkproto::cmd::kPkgStart, std::move(params), kQuickTimeout,
         [this, done](const link::AgentReply& reply) {
             if (!reply.ok) {
                 finish(done, failed<Reply<QString>>(reply));
                 return;
             }
             const QString job = QString::fromStdString(reply.body.value("job", std::string{}));
             LSW_INFO("packages: started job {}", job.toStdString());
             fetch_job(job, {});
             finish(done, Reply<QString>{Failure::None, {}, job});
         });
}

void PackagesService::run_queue(Done<QString> done) {
    if (queue_.isEmpty()) {
        finish(done, Reply<QString>{Failure::Invalid, QStringLiteral("the queue is empty"), {}});
        return;
    }
    if (!online_ || !rpc_.has_target()) {
        queue_waiting_ = true;
        Q_EMIT queue_changed();
        Q_EMIT start_windows_requested();
        finish(done, Reply<QString>{Failure::Offline, offline_text(), {}});
        return;
    }
    run(queue_request(), [this, done](const Reply<QString>& reply) {
        if (reply.ok()) {
            queue_.clear();
            queue_waiting_ = false;
            Q_EMIT queue_changed();
        }
        if (done) {
            done(reply);
        }
    });
}

void PackagesService::cancel(const QString& job, std::optional<int> item, Done<bool> done) {
    if (refuse_offline(done)) {
        return;
    }
    json params = {{"job", job.toStdString()}};
    if (item) {
        params["item"] = *item;
    }
    call(linkproto::cmd::kPkgCancel, std::move(params), kQuickTimeout,
         [this, done, job](const link::AgentReply& reply) {
             if (!reply.ok) {
                 finish(done, failed<Reply<bool>>(reply));
                 return;
             }
             fetch_job(job, {});
             finish(done, Reply<bool>{Failure::None, {}, true});
         });
}

void PackagesService::retry(const QString& job, const QVector<int>& items,
                            std::optional<pkg::Scope> scope, Done<QString> done) {
    if (refuse_offline(done)) {
        return;
    }
    fetch_job(job, [this, items, scope, done](const Reply<pkg::Job>& reply) {
        if (!reply.ok()) {
            if (done) {
                done(Reply<QString>{reply.failure, reply.error, {}});
            }
            return;
        }
        QVector<pkg::Op> ops;
        for (int i = 0; i < reply.value.items.size(); ++i) {
            const pkg::Item& item = reply.value.items[i];
            const bool picked = items.isEmpty() ? item.state == pkg::ItemState::Failed ||
                                                      item.state == pkg::ItemState::Cancelled
                                                : items.contains(i);
            if (picked) {
                ops.push_back({item.action, item.id, item.version, {}});
            }
        }
        if (ops.isEmpty()) {
            finish(done, Reply<QString>{
                             Failure::NoMatch, QStringLiteral("nothing in that job failed"), {}});
            return;
        }
        start_ops(ops, scope.value_or(reply.value.scope), false, done);
    });
}

void PackagesService::bootstrap(Done<QString> done) {
    if (refuse_offline(done)) {
        return;
    }
    call(linkproto::cmd::kPkgBootstrap, json::object(), kQuickTimeout,
         [this, done](const link::AgentReply& reply) {
             if (!reply.ok) {
                 finish(done, failed<Reply<QString>>(reply));
                 return;
             }
             const QString job = QString::fromStdString(reply.body.value("job", std::string{}));
             fetch_job(job, {});
             finish(done, Reply<QString>{Failure::None, {}, job});
         });
}

void PackagesService::forget_job(const QString& job) {
    const auto before = jobs_.size();
    jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(),
                               [&](const pkg::Job& j) { return j.id == job && !j.running(); }),
                jobs_.end());
    if (jobs_.size() != before) {
        Q_EMIT jobs_changed();
    }
}

void PackagesService::merge_job(const pkg::Job& job) {
    if (job.id.isEmpty()) {
        return;
    }
    bool ended = false;
    auto it =
        std::find_if(jobs_.begin(), jobs_.end(), [&](const pkg::Job& j) { return j.id == job.id; });
    if (it == jobs_.end()) {
        jobs_.push_back(job);
    } else {
        ended = it->running() && !job.running();
        *it = job;
    }
    std::stable_sort(jobs_.begin(), jobs_.end(), [](const pkg::Job& a, const pkg::Job& b) {
        if (a.running() != b.running()) {
            return a.running();
        }
        return a.started_at > b.started_at;
    });
    Q_EMIT job_updated(job.id);
    Q_EMIT jobs_changed();
    if (ended) {
        Q_EMIT job_finished(job.id);
        if (online_) {
            refresh_installed();
            if (!status_.available) {
                refresh_status();
            }
        }
    }
}

PackagesService::PackState PackagesService::pack_state(const pkg::Pack& pack) const {
    PackState state;
    state.total = static_cast<int>(pack.packages.size());
    for (const auto& ref : pack.packages) {
        if (installed_entry(ref.id) != nullptr) {
            ++state.installed;
        } else {
            state.missing.push_back(ref);
        }
    }
    return state;
}

PackagesService::Reply<pkg::Pack> PackagesService::create_pack(const pkg::Pack& pack) {
    if (packs_.find(pack.name)) {
        return {
            Failure::Invalid, QStringLiteral("a pack named %1 exists already").arg(pack.name), {}};
    }
    QString error;
    if (!packs_.save(pack, &error)) {
        return {Failure::Invalid, error, {}};
    }
    Q_EMIT packs_changed();
    return {Failure::None, {}, pack};
}

PackagesService::Reply<pkg::Pack> PackagesService::add_to_pack(const QString& name,
                                                               const QVector<pkg::PackRef>& refs) {
    auto pack = packs_.find(name);
    if (!pack) {
        return {Failure::NoMatch, QStringLiteral("no pack of yours is named %1").arg(name), {}};
    }
    for (const auto& ref : refs) {
        bool replaced = false;
        for (auto& existing : pack->packages) {
            if (same_id(existing.id, ref.id)) {
                existing = ref;
                replaced = true;
            }
        }
        if (!replaced) {
            pack->packages.push_back(ref);
        }
    }
    QString error;
    if (!packs_.save(*pack, &error)) {
        return {Failure::Invalid, error, {}};
    }
    Q_EMIT packs_changed();
    return {Failure::None, {}, *pack};
}

PackagesService::Reply<pkg::Pack> PackagesService::remove_from_pack(const QString& name,
                                                                    const QStringList& ids) {
    auto pack = packs_.find(name);
    if (!pack) {
        return {Failure::NoMatch, QStringLiteral("no pack of yours is named %1").arg(name), {}};
    }
    QStringList missing;
    for (const auto& id : ids) {
        if (!pack->contains(id)) {
            missing << id;
        }
        pack->packages.erase(
            std::remove_if(pack->packages.begin(), pack->packages.end(),
                           [&](const pkg::PackRef& r) { return same_id(r.id, id); }),
            pack->packages.end());
    }
    if (!missing.isEmpty()) {
        return {Failure::NoMatch,
                QStringLiteral("%1 has no %2").arg(pack->name, missing.join(QStringLiteral(", "))),
                {}};
    }
    QString error;
    if (!packs_.save(*pack, &error)) {
        return {Failure::Invalid, error, {}};
    }
    Q_EMIT packs_changed();
    return {Failure::None, {}, *pack};
}

PackagesService::Reply<pkg::Pack> PackagesService::rename_pack(const QString& from,
                                                               const QString& to) {
    QString error;
    if (to.trimmed().isEmpty()) {
        return {Failure::Invalid, QStringLiteral("a pack needs a name"), {}};
    }
    if (!packs_.rename(from, to, &error)) {
        return {error.startsWith(QLatin1String("no pack")) ? Failure::NoMatch : Failure::Invalid,
                error,
                {}};
    }
    Q_EMIT packs_changed();
    return {Failure::None, {}, packs_.find(to).value_or(pkg::Pack{})};
}

PackagesService::Reply<pkg::Pack> PackagesService::update_pack(const QString& name,
                                                               const pkg::Pack& pack) {
    const auto current = packs_.find(name);
    if (!current) {
        return {Failure::NoMatch, QStringLiteral("no pack of yours is named %1").arg(name), {}};
    }
    if (pack.name.trimmed().isEmpty()) {
        return {Failure::Invalid, QStringLiteral("a pack needs a name"), {}};
    }
    QString error;
    if (pack.name.compare(name, Qt::CaseInsensitive) != 0) {
        if (packs_.find(pack.name)) {
            return {Failure::Invalid,
                    QStringLiteral("a pack named %1 exists already").arg(pack.name),
                    {}};
        }
        if (!packs_.rename(name, pack.name, &error)) {
            return {Failure::Invalid, error, {}};
        }
    }
    pkg::Pack saved = pack;
    if (!packs_.save(saved, &error)) {
        return {Failure::Invalid, error, {}};
    }
    Q_EMIT packs_changed();
    return {Failure::None, {}, saved};
}

PackagesService::Reply<pkg::Pack> PackagesService::describe_pack(const QString& name,
                                                                 const QString& description) {
    auto pack = packs_.find(name);
    if (!pack) {
        return {Failure::NoMatch, QStringLiteral("no pack of yours is named %1").arg(name), {}};
    }
    pack->description = description;
    return update_pack(name, *pack);
}

PackagesService::Reply<bool> PackagesService::delete_pack(const QString& name) {
    QString error;
    if (!packs_.remove(name, &error)) {
        return {Failure::NoMatch, error, false};
    }
    Q_EMIT packs_changed();
    return {Failure::None, {}, true};
}

PackagesService::Reply<pkg::Pack> PackagesService::import_pack(const QString& path,
                                                               const QString& name) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {Failure::Invalid, QStringLiteral("could not read %1").arg(path), {}};
    }
    QString error;
    auto pack =
        pkg::PackStore::parse_import(file.readAll(), QFileInfo(path).completeBaseName(), &error);
    if (!pack) {
        return {Failure::Invalid, QStringLiteral("%1: %2").arg(path, error), {}};
    }
    if (!name.isEmpty()) {
        pack->name = name;
    }
    QString base = pack->name;
    for (int n = 2; packs_.find(pack->name); ++n) {
        pack->name = QStringLiteral("%1 (%2)").arg(base).arg(n);
    }
    if (!packs_.save(*pack, &error)) {
        return {Failure::Invalid, error, {}};
    }
    Q_EMIT packs_changed();
    return {Failure::None, {}, *pack};
}

PackagesService::Reply<QString> PackagesService::export_pack(const QString& name,
                                                             const QString& path) {
    const auto pack = packs_.find(name);
    if (!pack) {
        return {Failure::NoMatch, QStringLiteral("no pack is named %1").arg(name), {}};
    }
    QString error;
    if (!pkg::PackStore::write_file(*pack, path, &error)) {
        return {Failure::Invalid, error, {}};
    }
    return {Failure::None, {}, path};
}

PackagesService::Reply<pkg::Pack> PackagesService::save_queue_as_pack(const QString& name,
                                                                      const QString& description) {
    if (queue_.isEmpty()) {
        return {Failure::Invalid, QStringLiteral("the queue is empty"), {}};
    }
    return create_pack({name, description, queue_});
}

void PackagesService::save_installed_as_pack(const QString& name, const QString& description,
                                             Done<pkg::Pack> done) {
    if (refuse_offline(done)) {
        return;
    }
    refresh_installed([this, name, description, done](const Reply<QVector<pkg::Installed>>& reply) {
        if (!reply.ok()) {
            if (done) {
                done(Reply<pkg::Pack>{reply.failure, reply.error, {}});
            }
            return;
        }
        pkg::Pack pack{name, description, {}};
        for (const auto& entry : reply.value) {
            if (!entry.managed || lsw_own(entry)) {
                continue;
            }
            pack.packages.push_back(
                {entry.id, entry.pin.pinned ? entry.pin.version : QString{},
                 entry.source == QLatin1String("winget") ? QString{} : entry.source});
        }
        if (pack.packages.isEmpty()) {
            if (done) {
                done(Reply<pkg::Pack>{
                    Failure::NoMatch, QStringLiteral("winget sees nothing installed"), {}});
            }
            return;
        }
        const auto saved = create_pack(pack);
        if (done) {
            done(saved);
        }
    });
}

void PackagesService::apply_pack(const QString& name, pkg::Scope scope, bool interactive,
                                 Done<QString> done) {
    const auto pack = packs_.find(name);
    if (!pack) {
        finish(done, Reply<QString>{
                         Failure::NoMatch, QStringLiteral("no pack is named %1").arg(name), {}});
        return;
    }
    if (refuse_offline(done)) {
        return;
    }
    refresh_installed([this, pack = *pack, scope, interactive,
                       done](const Reply<QVector<pkg::Installed>>& reply) {
        if (!reply.ok()) {
            if (done) {
                done(Reply<QString>{reply.failure, reply.error, {}});
            }
            return;
        }
        const PackState state = pack_state(pack);
        if (state.missing.isEmpty()) {
            if (done) {
                done(Reply<QString>{Failure::None, {}, {}});
            }
            return;
        }
        pkg::Request request;
        request.refs = state.missing;
        request.scope = scope;
        request.interactive = interactive;
        run(request, done);
    });
}

nlohmann::json PackagesService::BrowseRow::to_json() const {
    json categories_json = json::array();
    for (const auto& key : categories) {
        categories_json.push_back(key.toStdString());
    }
    json tags_json = json::array();
    for (const auto& tag : tags) {
        tags_json.push_back(tag.toStdString());
    }
    return {
        {"id", id.toStdString()},
        {"name", name.toStdString()},
        {"publisher", publisher.toStdString()},
        {"version", version.toStdString()},
        {"categories", categories_json},
        {"tags", tags_json},
        {"release_date", release_date.isEmpty() ? json(nullptr) : json(release_date.toStdString())},
        {"short_description", short_description.toStdString()},
        {"build", build.isEmpty() ? json(nullptr) : json(build.toStdString())},
        {"builds", builds}};
}

nlohmann::json PackagesService::BrowsePage::to_json() const {
    json rows_json = json::array();
    for (const auto& row : rows) {
        rows_json.push_back(row.to_json());
    }
    return {{"title", title.toStdString()},
            {"total", total},
            {"page", page},
            {"pages", pages},
            {"packages", rows_json}};
}

nlohmann::json PackagesService::Count::to_json() const {
    json out = {{"name", name.toStdString()}, {"count", count}};
    if (!key.isEmpty() && key != name) {
        out["key"] = key.toStdString();
    }
    return out;
}

nlohmann::json PackagesService::CatalogStatus::to_json() const {
    return {
        {"state", state.toStdString()},
        {"packages", packages},
        {"fetched_at", fetched_at.isValid()
                           ? json(fetched_at.toUTC().toString(Qt::ISODate).toStdString())
                           : json(nullptr)},
        {"index_written_at", written_at.isEmpty() ? json(nullptr) : json(written_at.toStdString())},
        {"error", error.isEmpty() ? json(nullptr) : json(error.toStdString())},
        {"cache", dir.toStdString()},
        {"third_party_logos", third_party_logos}};
}

void PackagesService::use_settings(config::ManagerSettings* settings) {
    settings_ = settings;
    if (settings_ != nullptr) {
        logos_.set_third_party(
            settings_->bool_value(config::ManagerSettings::Key::kThirdPartyLogos));
    }
}

void PackagesService::set_third_party_logos(bool allowed) {
    if (settings_ != nullptr) {
        settings_->set_value(config::ManagerSettings::Key::kThirdPartyLogos, allowed);
    }
    if (logos_.third_party() == allowed) {
        return;
    }
    logos_.set_third_party(allowed);
    Q_EMIT logos_changed();
}

void PackagesService::with_index(std::function<void(std::shared_ptr<const winget::Index>)> then) {
    winget_.ensure([this, then = std::move(then)] {
        then(winget_.state() == winget::WingetCatalog::State::Ready ? winget_.index() : nullptr);
    });
}

PackagesService::Reply<QVector<pkg::SearchHit>>
PackagesService::index_search(const winget::Index& index, const SearchQuery& query) const {
    QVector<pkg::SearchHit> hits;
    for (const auto& hit :
         index.search(query.query, query.exact, query.count > 0 ? query.count : 50)) {
        hits.push_back({hit.entry->id,
                        hit.entry->title,
                        hit.entry->version, QStringLiteral("winget"), hit.match});
    }
    const bool none = hits.isEmpty();
    return {none ? Failure::NoMatch : Failure::None,
            none ? QStringLiteral("winget found nothing") : QString{}, hits};
}

void PackagesService::add_builds(pkg::Details& details) const {
    const auto index = winget_.index();
    const winget::IndexEntry* entry = index ? index->find(details.id) : nullptr;
    if (entry == nullptr) {
        return;
    }
    const auto family = index->family(*entry);
    if (family.size() < 2) {
        return;
    }
    details.name = entry->title;
    details.build = entry->build;
    for (const auto* member : family) {
        details.builds.push_back({member->id, member->build});
    }
}

void PackagesService::fill_installed(pkg::Details& details) const {
    if (const pkg::Installed* have = installed_entry(details.id)) {
        details.installed = pkg::InstalledRef{have->installed, {}, have->source};
        details.pin = have->pin;
    }
    for (auto& dependency : details.dependencies) {
        dependency.installed = installed_entry(dependency.id) != nullptr;
    }
}

PackagesService::BrowseRow PackagesService::row_of(const winget::Index& index,
                                                   const winget::IndexEntry& entry) const {
    BrowseRow row{entry.id,
                  entry.title,
                  entry.publisher,
                  entry.version,
                  winget::Categories::keys_of(entry.categories),
                  index.tag_names(entry),
                  {},
                  {},
                  entry.build,
                  entry.builds};
    if (const winget::Manifest* manifest = winget_.known_manifest(entry.id)) {
        row.release_date = manifest->details.release_date;
        row.short_description = manifest->details.short_description;
        if (!manifest->details.publisher.isEmpty()) {
            row.publisher = manifest->details.publisher;
        }
    }
    return row;
}

std::optional<PackagesService::BrowseRow> PackagesService::browse_row(const QString& id) const {
    const auto index = winget_.index();
    const winget::IndexEntry* entry = index ? index->find(id) : nullptr;
    if (entry == nullptr) {
        return std::nullopt;
    }
    return row_of(*index, *entry);
}

QString PackagesService::category_key(const QString& word) {
    const int index = winget::Categories::find(word);
    return index < 0 ? QString{} : winget::Categories::all()[index].key;
}

PackagesService::CatalogStatus PackagesService::catalog_status() const {
    CatalogStatus status;
    switch (winget_.state()) {
    case winget::WingetCatalog::State::Idle:
        status.state = QStringLiteral("not_loaded");
        break;
    case winget::WingetCatalog::State::Loading:
        status.state = QStringLiteral("loading");
        break;
    case winget::WingetCatalog::State::Ready:
        status.state = QStringLiteral("ready");
        break;
    case winget::WingetCatalog::State::Failed:
        status.state = QStringLiteral("unavailable");
        break;
    }
    if (const auto index = winget_.index()) {
        status.packages = index->size();
        status.written_at = index->written_at();
        status.fetched_at = winget_.fetched_at();
    }
    status.error = winget_.error();
    status.dir = winget_.dir();
    status.third_party_logos = logos_.third_party();
    return status;
}

void PackagesService::load_catalog(bool refresh, Done<CatalogStatus> done) {
    auto then = [this, done] {
        const CatalogStatus status = catalog_status();
        if (done) {
            const bool ready = winget_.state() == winget::WingetCatalog::State::Ready;
            done(Reply<CatalogStatus>{ready ? Failure::None : Failure::Unavailable,
                                      ready ? QString{} : unavailable_text(winget_), status});
        }
    };
    if (refresh) {
        winget_.refresh(std::move(then));
    } else {
        winget_.ensure(std::move(then));
    }
}

void PackagesService::browse(const BrowseQuery& query, Done<BrowsePage> done) {
    with_index([this, query, done](const std::shared_ptr<const winget::Index>& index) {
        using R = Reply<BrowsePage>;
        if (!index) {
            finish(done, R{Failure::Unavailable, unavailable_text(winget_), {}});
            return;
        }
        winget::Index::Filter filter;
        filter.variants = query.variants;
        QStringList title;
        if (!query.category.isEmpty()) {
            filter.category = winget::Categories::find(query.category);
            if (filter.category < 0) {
                QStringList keys;
                for (const auto& category : winget::Categories::all()) {
                    keys << category.key;
                }
                finish(done, R{Failure::Invalid,
                               QStringLiteral("no category is named %1; there are %2")
                                   .arg(query.category, keys.join(QStringLiteral(", "))),
                               {}});
                return;
            }
            title << winget::Categories::all()[filter.category].label;
        }
        if (!query.publisher.isEmpty()) {
            filter.publisher = index->publisher_named(query.publisher);
            if (filter.publisher.isEmpty()) {
                finish(done, R{Failure::NoMatch,
                               QStringLiteral("winget has no publisher %1").arg(query.publisher),
                               {}});
                return;
            }
            title << (title.isEmpty() ? filter.publisher
                                      : QStringLiteral("from %1").arg(filter.publisher));
        }
        if (!query.letter.isEmpty()) {
            const QString letter = query.letter.toUpper();
            if (letter.size() != 1 ||
                !(letter == QLatin1String("#") ||
                  (letter[0] >= QLatin1Char('A') && letter[0] <= QLatin1Char('Z')))) {
                finish(done,
                       R{Failure::Invalid,
                         QStringLiteral("--letter takes A to Z or #, not %1").arg(query.letter),
                         {}});
                return;
            }
            filter.letter = letter;
            title << QStringLiteral("starting with %1").arg(letter);
        }
        if (!query.tag.isEmpty()) {
            filter.tag = winget::Categories::normalize_tag(query.tag);
            title << QStringLiteral("tagged %1").arg(filter.tag);
        }
        QVector<const winget::IndexEntry*> list = index->filter(filter);
        if (!query.query.trimmed().isEmpty()) {
            QSet<const winget::IndexEntry*> allowed(list.begin(), list.end());
            list.clear();
            for (const auto& hit : index->search(query.query, false, 0)) {
                if (allowed.contains(hit.entry)) {
                    list.push_back(hit.entry);
                }
            }
            title << QStringLiteral("matching “%1”").arg(query.query.trimmed());
        }
        if (query.sort == Sort::Publisher) {
            std::stable_sort(list.begin(), list.end(), [](const auto* a, const auto* b) {
                return a->publisher.compare(b->publisher, Qt::CaseInsensitive) < 0;
            });
        }
        if (!title.isEmpty()) {
            title.first()[0] = title.first()[0].toUpper();
        }
        auto page = std::make_shared<BrowsePage>();
        page->title =
            title.isEmpty() ? QStringLiteral("All of winget") : title.join(QLatin1Char(' '));
        page->total = static_cast<int>(list.size());
        const int size = std::clamp(query.page_size, 1, 500);
        page->pages = std::max(1, (page->total + size - 1) / size);
        page->page = std::clamp(query.page, 1, page->pages);
        auto rows = std::make_shared<QVector<const winget::IndexEntry*>>(std::move(list));
        const auto answer = [this, index, rows, page, size, done] {
            for (int i = (page->page - 1) * size; i < std::min(page->total, page->page * size);
                 ++i) {
                page->rows.push_back(row_of(*index, *(*rows)[i]));
            }
            const bool none = page->total == 0;
            if (done) {
                done(R{none ? Failure::NoMatch : Failure::None,
                       none ? QStringLiteral("nothing in winget matches") : QString{}, *page});
            }
        };
        if (query.sort != Sort::Released || rows->isEmpty()) {
            QTimer::singleShot(0, this, answer);
            return;
        }
        if (rows->size() > kReleasedLimit) {
            finish(done, R{Failure::Invalid,
                           QStringLiteral("sorting by release date reads each package's manifest, "
                                          "so it takes at most %1 packages and this list has %2: "
                                          "narrow it with a tag, a publisher or a letter")
                               .arg(kReleasedLimit)
                               .arg(rows->size()),
                           {}});
            return;
        }
        auto left = std::make_shared<int>(static_cast<int>(rows->size()));
        for (const auto* entry : *rows) {
            winget_.manifest(entry->id, {}, [this, left, index, rows, answer](const auto&) {
                if (--*left > 0) {
                    return;
                }
                // Newest first; a package whose manifest gave no date goes last.
                const auto date = [this](const winget::IndexEntry* e) {
                    const auto* m = winget_.known_manifest(e->id);
                    return m != nullptr ? m->details.release_date : QString{};
                };
                std::stable_sort(rows->begin(), rows->end(),
                                 [&](const auto* a, const auto* b) { return date(a) > date(b); });
                answer();
            });
        }
    });
}

void PackagesService::categories(Done<QVector<Count>> done) {
    with_index([this, done](const std::shared_ptr<const winget::Index>& index) {
        if (!index) {
            finish(done,
                   Reply<QVector<Count>>{Failure::Unavailable, unavailable_text(winget_), {}});
            return;
        }
        QVector<Count> out;
        const auto counts = index->category_counts();
        for (int i = 0; i < counts.size(); ++i) {
            const auto& category = winget::Categories::all()[i];
            out.push_back({category.key, category.label, counts[i]});
        }
        finish(done, Reply<QVector<Count>>{Failure::None, {}, out});
    });
}

void PackagesService::publishers(const QString& filter, int limit, Done<QVector<Count>> done) {
    with_index([this, filter, limit, done](const std::shared_ptr<const winget::Index>& index) {
        if (!index) {
            finish(done,
                   Reply<QVector<Count>>{Failure::Unavailable, unavailable_text(winget_), {}});
            return;
        }
        QVector<Count> out;
        for (const auto& publisher : index->publishers(filter.trimmed())) {
            if (limit > 0 && out.size() >= limit) {
                break;
            }
            out.push_back({publisher.name, publisher.name, publisher.count});
        }
        const bool none = out.isEmpty();
        finish(done,
               Reply<QVector<Count>>{
                   none ? Failure::NoMatch : Failure::None,
                   none ? QStringLiteral("no publisher matches %1").arg(filter) : QString{}, out});
    });
}

QLocale PackagesService::ui_locale() {
    return QLocale(QLocale::English, QLocale::UnitedStates);
}

bool PackagesService::readable_tag(const QString& tag) {
    return winget::Categories::readable_in(tag, ui_locale());
}

QString PackagesService::build_label(const QString& build) {
    static const QHash<QString, QString> kinds{
        {QStringLiteral("x64"), QStringLiteral("64-bit")},
        {QStringLiteral("x86"), QStringLiteral("32-bit")},
        {QStringLiteral("arm64"), QStringLiteral("ARM64")},
        {QStringLiteral("exe"), QStringLiteral("EXE installer")},
        {QStringLiteral("msi"), QStringLiteral("MSI installer")},
        {QStringLiteral("msix"), QStringLiteral("MSIX package")},
        {QStringLiteral("appx"), QStringLiteral("AppX package")},
        {QStringLiteral("portable"), QStringLiteral("Portable")},
        {QStringLiteral("zip"), QStringLiteral("ZIP archive")}};
    if (const auto it = kinds.constFind(build.toLower()); it != kinds.constEnd()) {
        return *it;
    }
    if (build.isEmpty() || build.at(0).isUpper() || build.at(0).isDigit()) {
        return build;
    }
    // A language tag: its language, and its country when it names one, in English.
    const QString language_code = build.section(QLatin1Char('-'), 0, 0);
    const QLocale::Language language = QLocale::codeToLanguage(language_code);
    if (language == QLocale::AnyLanguage || language == QLocale::C) {
        return build;
    }
    QString label = QLocale::languageToString(language);
    const QString region = build.section(QLatin1Char('-'), 1, 1);
    const QLocale::Territory territory =
        region.size() == 2 ? QLocale::codeToTerritory(region) : QLocale::AnyTerritory;
    if (territory != QLocale::AnyTerritory) {
        label += QStringLiteral(" (%1)").arg(QLocale::territoryToString(territory));
    } else if (!region.isEmpty()) {
        label += QStringLiteral(" (%1)").arg(region);
    }
    return label;
}

void PackagesService::tags(const QString& category, int limit, bool all_scripts,
                           Done<QVector<Count>> done) {
    with_index([this, category, limit, all_scripts,
                done](const std::shared_ptr<const winget::Index>& index) {
        using R = Reply<QVector<Count>>;
        if (!index) {
            finish(done, R{Failure::Unavailable, unavailable_text(winget_), {}});
            return;
        }
        winget::Index::Filter filter;
        if (!category.isEmpty()) {
            filter.category = winget::Categories::find(category);
            if (filter.category < 0) {
                finish(done, R{Failure::Invalid,
                               QStringLiteral("no category is named %1").arg(category),
                               {}});
                return;
            }
        }
        QVector<Count> out;
        for (const auto& tag : index->top_tags(filter, 0)) {
            if (limit > 0 && out.size() >= limit) {
                break;
            }
            if (all_scripts || readable_tag(tag.name)) {
                out.push_back({tag.name, tag.name, tag.count});
            }
        }
        finish(done, R{Failure::None, {}, out});
    });
}

void PackagesService::logo(const QString& id, const QString& source, Done<QByteArray> done) {
    using R = Reply<QByteArray>;
    if (source == QLatin1String("msstore") || looks_like_store_id(id)) {
        // Store apps have no manifest to name a site: the Store's own catalog lists their logo.
        logos_.store(id, [done](const QByteArray& image) {
            if (done) {
                done(R{Failure::None, {}, image});
            }
        });
        return;
    }
    with_index([this, id, done](const std::shared_ptr<const winget::Index>& index) {
        const winget::IndexEntry* entry = index ? index->find(id) : nullptr;
        if (entry == nullptr) {
            finish(done, R{Failure::None, {}, {}});
            return;
        }
        const auto deliver = [done](const QByteArray& image) {
            if (done) {
                done(R{Failure::None, {}, image});
            }
        };
        // Where its logo came from last time: asked for at once, beside the manifest. The
        // manifest is still read, for the card's description, and corrects the source for the
        // next time when it moved.
        const auto* pick = catalog_.find(id);
        const bool pick_wants_site = pick != nullptr && pick->site_logo;
        // The manifest's icon unless it is wrong: the pick says so, or another publisher's
        // package names the same one.
        const auto icon_for = [this, id, pick_wants_site](const QString& icon_url) {
            return pick_wants_site || logos_.icon_shared(id, icon_url) ? QString{} : icon_url;
        };
        // A known source that names nothing usable waits for the manifest, which may name more.
        auto known = logos_.source_of(id);
        if (known && icon_for(known->icon_url).isEmpty() && known->domain.isEmpty()) {
            known.reset();
        }
        if (known) {
            logos_.fetch(icon_for(known->icon_url), known->domain, deliver);
        }
        winget_.manifest(id, {},
                         [this, id, known, icon_for, revision = entry->hash8,
                          deliver](const auto& got) {
                             if (!got.value) {
                                 if (!known) {
                                     deliver({});
                                 }
                                 return;
                             }
                             Q_EMIT manifest_read(id);
                             QString domain = got.value->logo_domain();
                             if (domain.isEmpty()) {
                                 if (const auto* pick = catalog_.find(id); pick != nullptr) {
                                     domain = pick->site;
                                 }
                             }
                             if (domain.isEmpty()) {
                                 domain = got.value->installer_domain();
                             }
                             const winget::PackageLogos::Source found{got.value->icon_url,
                                                                      domain, revision};
                             logos_.remember(id, found);
                             // Asked for at once only when it was not known, or moved.
                             if (!known || known->icon_url != found.icon_url ||
                                 known->domain != found.domain) {
                                 logos_.fetch(icon_for(found.icon_url), found.domain, deliver);
                             }
                         });
    });
}

}  // namespace lsw::host::services
