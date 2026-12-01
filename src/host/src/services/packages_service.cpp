#include "lsw/host/services/packages_service.hpp"

#include "lsw/base/log.hpp"
#include "lsw/host/link/agent_reply.hpp"
#include "lsw/host/link/agent_rpc_client.hpp"
#include "lsw/linkproto/commands.hpp"

#include <QFile>
#include <QFileInfo>
#include <QMetaObject>
#include <QPointer>
#include <QTimer>
#include <algorithm>
#include <nlohmann/json.hpp>
#include <utility>

namespace lsw::host::services {

namespace {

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

}  // namespace

PackagesService::PackagesService(link::AgentRpcClient& rpc, QString packs_dir, QObject* parent)
    : QObject(parent), rpc_(rpc), packs_(std::move(packs_dir)) {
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
                   found.push_back({hit.id,
                                    hit.name,
                                    {},
                                    entry != nullptr ? entry->category : QString{},
                                    hit.version,
                                    hit.source,
                                    false});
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
        row["starter"] = pack.starter;
        out.push_back(std::move(row));
    }
    return out;
}

void PackagesService::show(const QString& id, const QString& source, bool versions,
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
            }
        } else if (request.verb == Verb::Upgrade) {
            if (have == nullptr) {
                absent << ref.id;
                continue;
            }
            op.action = pkg::Action::Upgrade;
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
    if (!pack || pack->starter) {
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
    if (!pack || pack->starter) {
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
    if (!current || current->starter) {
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
    saved.starter = false;
    if (!packs_.save(saved, &error)) {
        return {Failure::Invalid, error, {}};
    }
    Q_EMIT packs_changed();
    return {Failure::None, {}, saved};
}

PackagesService::Reply<pkg::Pack> PackagesService::describe_pack(const QString& name,
                                                                 const QString& description) {
    auto pack = packs_.find(name);
    if (!pack || pack->starter) {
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
    return create_pack({name, description, queue_, false});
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
        pkg::Pack pack{name, description, {}, false};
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

}  // namespace lsw::host::services
