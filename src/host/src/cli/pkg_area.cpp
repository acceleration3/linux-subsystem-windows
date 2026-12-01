#include "lsw/host/cli/pkg_area.hpp"

#include "lsw/host/cli/guest_access.hpp"
#include "lsw/host/config/manager_settings.hpp"
#include "lsw/host/services/packages_service.hpp"

#include <QBuffer>
#include <QDir>
#include <QEventLoop>
#include <QFileInfo>
#include <QHash>
#include <QImageReader>
#include <QRegularExpression>
#include <QSaveFile>
#include <QTextStream>
#include <QTimer>
#include <cstdio>
#include <nlohmann/json.hpp>
#include <optional>
#include <unistd.h>

namespace lsw::host::cli {

namespace {

using services::PackagesService;
using Failure = PackagesService::Failure;
using Verb = services::pkg::Request::Verb;
namespace pkg = services::pkg;
using nlohmann::json;
using Tone = Output::Tone;
using Shown = PackagesService::Shown;

template<typename T>
PackagesService::Reply<T> wait(const std::function<void(PackagesService::Done<T>)>& start) {
    std::optional<PackagesService::Reply<T>> out;
    QEventLoop loop;
    start([&](const PackagesService::Reply<T>& reply) {
        out = reply;
        loop.quit();
    });
    if (!out) {
        loop.exec();
    }
    return *out;
}

ExitCode code_of(Failure failure) {
    switch (failure) {
    case Failure::None:
        return ExitCode::Done;
    case Failure::Offline:
    case Failure::TooOld:
    case Failure::Unavailable:
        return ExitCode::Offline;
    case Failure::NoMatch:
        return ExitCode::NoMatch;
    case Failure::Invalid:
        return ExitCode::Usage;
    case Failure::Agent:
        break;
    }
    return ExitCode::Failed;
}

QString hint_of(Failure failure) {
    switch (failure) {
    case Failure::TooOld:
        return QStringLiteral("Update it on the manager's Maintenance page.");
    case Failure::Offline:
        return QStringLiteral("Without --no-start, the command starts Windows.");
    default:
        break;
    }
    return {};
}

template<typename T>
ExitCode report(Output& out, const PackagesService::Reply<T>& reply) {
    if (reply.ok()) {
        return ExitCode::Done;
    }
    out.error(reply.error.isEmpty() ? QStringLiteral("it failed") : reply.error,
              hint_of(reply.failure));
    if (out.json()) {
        out.document({{"error", reply.error.toStdString()}});
    }
    return code_of(reply.failure);
}

QString age(const QDateTime& when) {
    if (!when.isValid()) {
        return QStringLiteral("never");
    }
    const qint64 seconds = when.secsTo(QDateTime::currentDateTime());
    if (seconds < 60) {
        return QStringLiteral("just now");
    }
    if (seconds < 3600) {
        return QStringLiteral("%1 min ago").arg(seconds / 60);
    }
    if (seconds < 86400) {
        return QStringLiteral("%1 h ago").arg(seconds / 3600);
    }
    return QStringLiteral("%1 days ago").arg(seconds / 86400);
}

QStringList source_row(const pkg::Source& source) {
    const QString name = source.name + QStringLiteral(" in Windows");
    if (source.refreshed_at.isValid()) {
        return {name, source.refreshed_at.toLocalTime().toString(Qt::ISODate),
                age(source.refreshed_at)};
    }
    // The Store is a REST source: winget asks it each time and keeps no copy to date.
    if (source.name.compare(QLatin1String("msstore"), Qt::CaseInsensitive) == 0) {
        return {name, QStringLiteral("—"), QStringLiteral("asked live, no copy kept")};
    }
    return {name, QStringLiteral("never"), QStringLiteral("not refreshed yet")};
}

QString item_line(const pkg::Item& item) {
    QString line = pkg::item_status(item);
    if (item.state == pkg::ItemState::Downloading && item.bytes && item.total_bytes &&
        *item.total_bytes > 0) {
        line += QStringLiteral("  %1%").arg(*item.bytes * 100 / *item.total_bytes);
    }
    if (const QString progress = pkg::item_progress(item); !progress.isEmpty()) {
        line += QStringLiteral("  ") + progress;
    }
    return line;
}

QString item_note(const pkg::Item& item, const QString& user) {
    QString note = pkg::item_status(item);
    if (const QString hint = pkg::reason_hint(item, user); !hint.isEmpty()) {
        note += QStringLiteral(" · ") + hint;
    }
    return note;
}

QString job_state(const pkg::Job& job) {
    if (job.running()) {
        return QStringLiteral("running");
    }
    if (job.failed() > 0) {
        return QStringLiteral("failed");
    }
    if (job.count(pkg::ItemState::Cancelled) > 0) {
        return QStringLiteral("cancelled");
    }
    return job.restart_needed() ? QStringLiteral("restart needed") : QStringLiteral("done");
}

QString job_title(const pkg::Job& job) {
    QHash<pkg::Action, int> counts;
    for (const auto& item : job.items) {
        ++counts[item.action];
    }
    QStringList parts;
    for (const auto action : {pkg::Action::Install, pkg::Action::Upgrade, pkg::Action::Uninstall}) {
        if (counts.value(action) > 0) {
            parts
                << QStringLiteral("%1 %2").arg(pkg::action_word(action)).arg(counts.value(action));
        }
    }
    return parts.join(QStringLiteral(", "));
}

bool confirm(Output& out, const Invocation& invocation, const QString& question) {
    if (invocation.yes || ::isatty(::fileno(stdin)) == 0) {
        return true;
    }
    out.note(question + QStringLiteral(" [y/N] "));
    QTextStream in(stdin);
    const QString answer = in.readLine().trimmed().toLower();
    return answer == QLatin1String("y") || answer == QLatin1String("yes");
}

class Session {
public:
    Session(const Invocation& invocation, Context& context, PackagesService& service)
        : inv_(invocation), ctx_(context), out_(context.out), service_(service) {}

    ExitCode run();

private:
    // Starts Windows when it may and waits for it. On failure, with --json, the error is the
    // document, unless the command writes its own.
    ExitCode connect(bool document_failure = true);
    // Runs start without Windows first; when only Windows can answer (Offline) and the command
    // may start it, starts it and runs start again.
    template<typename T>
    PackagesService::Reply<T> attempt(const std::function<void(PackagesService::Done<T>)>& start);
    void peek();
    ExitCode follow(const QString& id);
    ExitCode started(const PackagesService::Reply<QString>& reply);
    std::optional<pkg::Request> request(Verb verb);

    ExitCode status();
    ExitCode sources();
    ExitCode bootstrap();
    ExitCode search();
    ExitCode show();
    ExitCode list();
    ExitCode change(Verb verb);
    ExitCode jobs();
    ExitCode log();
    ExitCode cancel();
    ExitCode retry();
    ExitCode pack_list();
    ExitCode pack_show();
    ExitCode pack_apply();
    ExitCode pack_export();
    ExitCode pack_import();
    ExitCode pack_new();
    ExitCode pack_add();
    ExitCode pack_remove();
    ExitCode pack_delete();
    ExitCode pack_rename();
    ExitCode pack_describe();
    ExitCode pack_done(const PackagesService::Reply<pkg::Pack>& reply, const QString& what);
    ExitCode browse();
    ExitCode categories();
    ExitCode publishers();
    ExitCode tags();
    ExitCode logo();
    ExitCode logos();
    [[nodiscard]] int count_option(int fallback, bool* ok) const;

    const Invocation& inv_;
    Context& ctx_;
    Output& out_;
    PackagesService& service_;
    QString windows_error_;
};

ExitCode Session::connect(bool document_failure) {
    QString why;
    const ExitCode code = ctx_.guest.ensure(!inv_.no_start, out_, &why);
    if (code != ExitCode::Done) {
        out_.error(why, inv_.no_start ? QString{} : hint_of(Failure::Offline));
        if (document_failure) {
            out_.document({{"error", why.toStdString()}});
        }
        windows_error_ = why;
        return code;
    }
    service_.set_online(true, false);
    return ExitCode::Done;
}

template<typename T>
PackagesService::Reply<T>
Session::attempt(const std::function<void(PackagesService::Done<T>)>& start) {
    auto reply = wait<T>(start);
    if (reply.failure != Failure::Offline || service_.online() || inv_.no_start) {
        return reply;
    }
    QString why;
    if (ctx_.guest.ensure(true, out_, &why) != ExitCode::Done) {
        return {Failure::Offline, why, {}};
    }
    service_.set_online(true, false);
    return wait<T>(start);
}

void Session::peek() {
    if (!service_.online() && ctx_.guest.answers_now()) {
        service_.set_online(true, false);
    }
}

ExitCode Session::run() {
    using Handler = ExitCode (Session::*)();
    static const QHash<QString, Handler> handlers{
        {QStringLiteral("status"), &Session::status},
        {QStringLiteral("sources"), &Session::sources},
        {QStringLiteral("bootstrap"), &Session::bootstrap},
        {QStringLiteral("search"), &Session::search},
        {QStringLiteral("show"), &Session::show},
        {QStringLiteral("list"), &Session::list},
        {QStringLiteral("jobs"), &Session::jobs},
        {QStringLiteral("log"), &Session::log},
        {QStringLiteral("cancel"), &Session::cancel},
        {QStringLiteral("retry"), &Session::retry},
        {QStringLiteral("pack list"), &Session::pack_list},
        {QStringLiteral("pack show"), &Session::pack_show},
        {QStringLiteral("pack apply"), &Session::pack_apply},
        {QStringLiteral("pack export"), &Session::pack_export},
        {QStringLiteral("pack import"), &Session::pack_import},
        {QStringLiteral("pack new"), &Session::pack_new},
        {QStringLiteral("pack add"), &Session::pack_add},
        {QStringLiteral("pack remove"), &Session::pack_remove},
        {QStringLiteral("pack delete"), &Session::pack_delete},
        {QStringLiteral("pack rename"), &Session::pack_rename},
        {QStringLiteral("pack describe"), &Session::pack_describe},
        {QStringLiteral("browse"), &Session::browse},
        {QStringLiteral("categories"), &Session::categories},
        {QStringLiteral("publishers"), &Session::publishers},
        {QStringLiteral("tags"), &Session::tags},
        {QStringLiteral("logo"), &Session::logo},
        {QStringLiteral("logos"), &Session::logos},
    };
    static const QHash<QString, Verb> verbs{
        {QStringLiteral("install"), Verb::Install},     {QStringLiteral("upgrade"), Verb::Upgrade},
        {QStringLiteral("uninstall"), Verb::Uninstall}, {QStringLiteral("pin"), Verb::Pin},
        {QStringLiteral("unpin"), Verb::Unpin},
    };
    if (const auto verb = verbs.find(inv_.command); verb != verbs.end()) {
        return change(*verb);
    }
    const auto handler = handlers.find(inv_.command);
    return handler == handlers.end() ? ExitCode::Usage : (this->*(*handler))();
}

ExitCode Session::status() {
    if (const ExitCode code = connect(); code != ExitCode::Done) {
        return code;
    }
    const auto reply = wait<pkg::Status>([&](auto done) { service_.refresh_status(done); });
    if (!reply.ok()) {
        return report(out_, reply);
    }
    const pkg::Status& s = reply.value;
    out_.document(s.to_json());
    if (s.available) {
        out_.line(QStringLiteral("winget %1 in Windows").arg(s.winget_version), Tone::Ok);
    } else {
        out_.line(QStringLiteral("winget is not available: %1").arg(s.reason), Tone::Warn);
        out_.line(QStringLiteral("lsw pkg bootstrap installs App Installer, which brings it."),
                  Tone::Faint);
    }
    QStringList names;
    for (const auto& source : s.sources) {
        names << source.name;
    }
    if (!names.isEmpty()) {
        out_.line(QStringLiteral("sources %1").arg(names.join(QStringLiteral(", "))));
    }
    return s.available ? ExitCode::Done : ExitCode::Offline;
}

ExitCode Session::sources() {
    const bool refresh = inv_.flag(QStringLiteral("refresh"));
    out_.progress(refresh ? QStringLiteral("Refreshing winget's index on this computer…")
                          : QStringLiteral("Reading winget's index on this computer…"));
    const auto index = wait<PackagesService::CatalogStatus>(
        [&](auto done) { service_.load_catalog(refresh, done); });
    out_.progress_done();
    QVector<QStringList> rows;
    rows.push_back({QStringLiteral("winget's index on this computer"),
                    index.value.fetched_at.isValid()
                        ? index.value.fetched_at.toLocalTime().toString(Qt::ISODate)
                        : QStringLiteral("never"),
                    !index.ok() ? index.error
                    : index.value.error.isEmpty()
                        ? QStringLiteral("%1 packages · checked %2")
                              .arg(index.value.packages)
                              .arg(age(index.value.fetched_at))
                        // The copy kept when a refresh failed: say so.
                        : QStringLiteral("%1 packages · checked %2 · not refreshed: %3")
                              .arg(index.value.packages)
                              .arg(age(index.value.fetched_at), index.value.error)});
    json doc = {{"index", index.value.to_json()}, {"sources", json::array()}};
    const ExitCode code = connect(false);
    if (code != ExitCode::Done) {
        doc["error"] = windows_error_.toStdString();
    }
    if (code == ExitCode::Done) {
        if (refresh) {
            out_.progress(QStringLiteral("Refreshing winget's sources in Windows…"));
        }
        const auto reply = wait<pkg::Status>([&](auto done) {
            refresh ? service_.refresh_sources(done) : service_.refresh_status(done);
        });
        if (!reply.ok()) {
            out_.document(doc);
            return report(out_, reply);
        }
        doc["sources"] = reply.value.to_json()["sources"];
        for (const auto& source : reply.value.sources) {
            rows.push_back(source_row(source));
        }
    }
    out_.document(doc);
    out_.table({QStringLiteral("SOURCE"), QStringLiteral("REFRESHED"), QString{}}, rows);
    return code;
}

ExitCode Session::bootstrap() {
    if (const ExitCode code = connect(); code != ExitCode::Done) {
        return code;
    }
    return started(wait<QString>([&](auto done) { service_.bootstrap(done); }));
}

ExitCode Session::search() {
    PackagesService::FindQuery query;
    query.query = inv_.args.join(QLatin1Char(' '));
    if (const QString word = inv_.value(QStringLiteral("category")); !word.isEmpty()) {
        query.category = service_.catalog().category_of(word);
        if (query.category.isEmpty()) {
            out_.error(QStringLiteral("no category is named %1").arg(word),
                       QStringLiteral("Categories: %1.")
                           .arg(service_.catalog().categories().join(QStringLiteral(", "))));
            return ExitCode::Usage;
        }
    }
    query.live = inv_.flag(QStringLiteral("all"));
    query.source = inv_.value(QStringLiteral("source"));
    query.exact = inv_.flag(QStringLiteral("exact"));
    bool ok = false;
    const int count = inv_.value(QStringLiteral("count")).toInt(&ok);
    query.count = ok && count > 0 ? count : 50;
    if (query.live) {
        out_.progress(query.source == QLatin1String("msstore")
                          ? QStringLiteral("Searching the Microsoft Store in Windows…")
                          : QStringLiteral("Searching all of winget…"));
    }
    const auto reply =
        attempt<QVector<PackagesService::Found>>([&](auto done) { service_.find(query, done); });
    out_.progress_done();
    if (!reply.ok()) {
        const ExitCode code = report(out_, reply);
        if (reply.failure == Failure::NoMatch && !query.live) {
            out_.note(out_.paint(QStringLiteral("--all searches all of winget."), Tone::Faint,
                                 out_.err_is_tty()));
        }
        return code;
    }
    json doc = json::array();
    QVector<QStringList> rows;
    int picks = 0;
    for (const auto& found : reply.value) {
        doc.push_back(found.to_json());
        picks += found.from_catalog ? 1 : 0;
        if (query.live) {
            rows.push_back({found.id, found.name, found.publisher, found.version,
                            found.from_catalog ? found.category : found.source});
        } else {
            rows.push_back({found.id, found.name, found.publisher, found.category});
        }
    }
    out_.document(doc);
    out_.table(query.live ? QStringList{QStringLiteral("ID"), QStringLiteral("NAME"),
                                        QStringLiteral("PUBLISHER"), QStringLiteral("VERSION"),
                                        QStringLiteral("CATEGORY / SOURCE")}
                          : QStringList{QStringLiteral("ID"), QStringLiteral("NAME"),
                                        QStringLiteral("PUBLISHER"), QStringLiteral("CATEGORY")},
               rows,
               query.live ? QStringLiteral("%1 from LSW's catalog, %2 more from winget · lsw pkg "
                                           "show <id> for one, lsw pkg browse to look around")
                                .arg(picks)
                                .arg(reply.value.size() - picks)
                          : QStringLiteral("%1 from LSW's catalog · --all adds the rest of "
                                           "winget, Windows off or not · lsw pkg show <id> for "
                                           "one")
                                .arg(picks));
    return ExitCode::Done;
}

ExitCode Session::show() {
    // The details come from winget's index on this computer; whether it is installed only
    // Windows knows, so it is asked when it already runs.
    peek();
    const QString id = inv_.args.first();
    const auto reply = attempt<pkg::Details>([&](auto done) {
        service_.show(id, inv_.value(QStringLiteral("source")),
                      inv_.flag(QStringLiteral("versions")), done);
    });
    if (!reply.ok()) {
        return report(out_, reply);
    }
    const pkg::Details& d = reply.value;
    out_.document(d.to_json());
    out_.line(QStringLiteral("%1  %2").arg(d.name, d.id), Tone::Bold);
    QVector<QStringList> rows;
    const auto add = [&](const QString& key, const QString& value) {
        if (!value.isEmpty()) {
            rows.push_back({key, value});
        }
    };
    add(QStringLiteral("Publisher"), d.publisher);
    add(QStringLiteral("Version"), d.version);
    add(QStringLiteral("Released"), d.release_date);
    if (service_.online()) {
        add(QStringLiteral("Installed"),
            d.installed
                ? (d.installed->scope.isEmpty()
                       ? d.installed->version
                       : QStringLiteral("%1 (%2)").arg(d.installed->version, d.installed->scope))
                : QStringLiteral("no"));
    } else {
        add(QStringLiteral("Installed"), QStringLiteral("unknown: Windows is off"));
    }
    if (d.pin.pinned) {
        add(QStringLiteral("Pinned"),
            d.pin.version.isEmpty() ? QStringLiteral("yes") : d.pin.version);
    }
    add(QStringLiteral("License"), d.license);
    add(QStringLiteral("Installer"),
        QStringList{d.installer_type, d.architectures.join(QLatin1Char('/'))}
            .filter(QRegularExpression(QStringLiteral(".")))
            .join(QStringLiteral(", ")));
    add(QStringLiteral("Scopes"), d.scopes.join(QStringLiteral(", ")));
    if (d.requires_elevation) {
        add(QStringLiteral("Elevation"),
            *d.requires_elevation ? QStringLiteral("needed") : QStringLiteral("not needed"));
    }
    QStringList deps;
    for (const auto& dep : d.dependencies) {
        deps << dep.id + (dep.installed ? QStringLiteral(" (installed)") : QString{});
    }
    add(QStringLiteral("Depends on"), deps.join(QStringLiteral(", ")));
    add(QStringLiteral("Homepage"), d.homepage);
    if (d.publisher_url != d.homepage) {
        add(QStringLiteral("Publisher site"), d.publisher_url);
    }
    add(QStringLiteral("Release notes"), d.release_notes_url);
    add(QStringLiteral("Tags"), d.tags.join(QStringLiteral(", ")));
    if (d.builds.size() > 1) {
        add(QStringLiteral("Build"), d.build.isEmpty() ? QStringLiteral("standard")
                                                       : PackagesService::build_label(d.build));
        QStringList others;
        for (const auto& build : d.builds) {
            if (build.id.compare(d.id, Qt::CaseInsensitive) != 0) {
                others << build.id;
            }
        }
        add(QStringLiteral("Other builds"),
            others.size() <= 6 ? others.join(QStringLiteral(", "))
                               : QStringLiteral("%1, … %2 in all (--json lists them)")
                                     .arg(others.mid(0, 4).join(QStringLiteral(", ")))
                                     .arg(others.size()));
    }
    add(QStringLiteral("Versions"), d.versions.join(QStringLiteral(" ")));
    out_.table({QString{}, QString{}}, rows);
    if (!d.description.isEmpty()) {
        out_.line(QString{});
        out_.line(d.description);
    }
    return ExitCode::Done;
}

ExitCode Session::list() {
    if (const ExitCode code = connect(); code != ExitCode::Done) {
        return code;
    }
    out_.progress(QStringLiteral("Asking winget what is installed…"));
    const auto reply =
        wait<QVector<pkg::Installed>>([&](auto done) { service_.refresh_installed(done); });
    if (!reply.ok()) {
        return report(out_, reply);
    }
    const bool upgradable = inv_.flag(QStringLiteral("upgradable"));
    const bool all = inv_.flag(QStringLiteral("all"));
    const Shown shown = upgradable                            ? Shown::Updates
                        : inv_.flag(QStringLiteral("pinned")) ? Shown::Pinned
                        : all                                 ? Shown::All
                                                              : Shown::Managed;
    json doc = json::array();
    QVector<QStringList> rows;
    QStringList held;
    for (const auto& entry : service_.installed()) {
        if (entry.held()) {
            held << entry.id;
        }
    }
    for (const auto& entry : service_.installed_shown(shown)) {
        doc.push_back(entry.to_json());
        QString available = entry.available;
        if (entry.held()) {
            available += QStringLiteral(" held");
        }
        rows.push_back({entry.id, entry.installed, available,
                        entry.managed ? entry.source : QStringLiteral("Windows")});
    }
    out_.document(doc);
    QString foot;
    if (upgradable) {
        foot = QStringLiteral("%1 updates").arg(service_.update_count());
        if (!held.isEmpty()) {
            foot += QStringLiteral(", %1 held by a pin (%2)")
                        .arg(held.size())
                        .arg(held.join(QStringLiteral(", ")));
        }
        foot += QStringLiteral(" · lsw pkg upgrade --all");
    } else {
        foot = QStringLiteral("%1 known to winget, %2 more that Windows lists")
                   .arg(service_.managed_count())
                   .arg(service_.unmanaged_count());
        if (!all) {
            foot += QStringLiteral(" · --all shows them");
        }
    }
    out_.table({QStringLiteral("ID"), QStringLiteral("INSTALLED"), QStringLiteral("AVAILABLE"),
                QStringLiteral("SOURCE")},
               rows, foot);
    return ExitCode::Done;
}

std::optional<pkg::Request> Session::request(Verb verb) {
    pkg::Request::CliInput input;
    input.positional = inv_.args;
    input.scope = inv_.value(QStringLiteral("scope"));
    input.version = inv_.value(QStringLiteral("version"));
    input.interactive = inv_.flag(QStringLiteral("interactive"));
    input.all = inv_.flag(QStringLiteral("all"));
    QString error;
    auto parsed = pkg::Request::from_cli(verb, input, &error);
    if (!parsed) {
        out_.error(error);
    }
    return parsed;
}

ExitCode Session::change(Verb verb) {
    const auto parsed = request(verb);
    if (!parsed) {
        return ExitCode::Usage;
    }
    if (verb == Verb::Uninstall && !confirm(out_, inv_,
                                            QStringLiteral("Uninstall %1 from Windows?")
                                                .arg(inv_.args.join(QStringLiteral(", "))))) {
        return ExitCode::Failed;
    }
    if (const ExitCode code = connect(); code != ExitCode::Done) {
        return code;
    }
    const auto reply = wait<QString>([&](auto done) { service_.run(*parsed, done); });
    if (verb == Verb::Pin || verb == Verb::Unpin) {
        if (reply.ok()) {
            out_.document({{"ok", true}});
            out_.line(verb == Verb::Pin
                          ? QStringLiteral("%1 is pinned; upgrade --all skips it.")
                                .arg(parsed->refs.first().id)
                          : QStringLiteral("%1 is no longer pinned.").arg(parsed->refs.first().id));
        }
        return report(out_, reply);
    }
    if (reply.failure == Failure::NoMatch) {
        const ExitCode code = report(out_, reply);
        out_.note(out_.paint(QStringLiteral("lsw pkg list --all shows what is installed."),
                             Tone::Faint, out_.err_is_tty()));
        return code;
    }
    return started(reply);
}

ExitCode Session::started(const PackagesService::Reply<QString>& reply) {
    if (!reply.ok()) {
        return report(out_, reply);
    }
    if (reply.value.isEmpty()) {
        out_.document({{"job", nullptr}});
        out_.line(QStringLiteral("Nothing to do: everything is installed already."));
        return ExitCode::Done;
    }
    if (inv_.flag(QStringLiteral("detach"))) {
        out_.document({{"job", reply.value.toStdString()}});
        out_.line(
            QStringLiteral("Job %1 runs in Windows · lsw pkg jobs --follow %1").arg(reply.value));
        return ExitCode::Done;
    }
    return follow(reply.value);
}

ExitCode Session::follow(const QString& id) {
    out_.note(out_.paint(QStringLiteral("Job %1 runs in Windows; Ctrl+C stops following, not the "
                                        "job.")
                             .arg(id),
                         Tone::Faint, out_.err_is_tty()));
    QHash<int, pkg::ItemState> seen;
    QEventLoop loop;
    std::optional<pkg::Job> last;
    const auto render = [&] {
        const pkg::Job* job = service_.job(id);
        if (job == nullptr) {
            return;
        }
        last = *job;
        for (int i = 0; i < job->items.size(); ++i) {
            const pkg::Item& item = job->items[i];
            const bool changed = !seen.contains(i) || seen.value(i) != item.state;
            seen[i] = item.state;
            if (item.finished() && changed) {
                const Tone tone = item.state == pkg::ItemState::Done        ? Tone::Ok
                                  : item.state == pkg::ItemState::Failed    ? Tone::Bad
                                  : item.state == pkg::ItemState::Cancelled ? Tone::Faint
                                                                            : Tone::Warn;
                const QString mark = item.state == pkg::ItemState::Done     ? QStringLiteral("✓")
                                     : item.state == pkg::ItemState::Failed ? QStringLiteral("✗")
                                                                            : QStringLiteral("•");
                out_.note(QStringLiteral(" %1 %2 %3 %4")
                              .arg(out_.paint(mark, tone, out_.err_is_tty()),
                                   item.id.leftJustified(28), item.version.leftJustified(12),
                                   item_note(item, ctx_.guest_user)));
            } else if (item.active()) {
                out_.progress(QStringLiteral(" ▸ %1 %2 %3")
                                  .arg(item.id.leftJustified(28), item.version.leftJustified(12),
                                       item_line(item)));
            }
        }
        if (!job->running()) {
            loop.quit();
        }
    };
    const auto connection = QObject::connect(&service_, &PackagesService::job_updated, &loop,
                                             [&](const QString& updated) {
                                                 if (updated == id) {
                                                     render();
                                                 }
                                             });
    QTimer poll;
    QObject::connect(&poll, &QTimer::timeout, &loop, [&] { service_.fetch_job(id, {}); });
    poll.start(1500);
    service_.fetch_job(id, {});
    loop.exec();
    QObject::disconnect(connection);
    out_.progress_done();
    if (!last) {
        return ExitCode::Failed;
    }
    out_.document(last->to_json());
    QVector<QStringList> rows;
    for (const auto& item : last->items) {
        rows.push_back({item.id, pkg::action_word(item.action), pkg::state_word(item.state),
                        item_note(item, ctx_.guest_user)});
    }
    out_.table({QStringLiteral("ID"), QStringLiteral("ACTION"), QStringLiteral("STATE"),
                QStringLiteral("NOTE")},
               rows);
    if (last->restart_needed()) {
        out_.note(QStringLiteral("note: Windows must restart to finish; the manager's Restart "
                                 "button or a restart from Windows does it."));
    }
    return last->failed() > 0 ? ExitCode::Failed : ExitCode::Done;
}

ExitCode Session::jobs() {
    if (const ExitCode code = connect(); code != ExitCode::Done) {
        return code;
    }
    if (!inv_.args.isEmpty()) {
        const QString id = inv_.args.first();
        if (inv_.flag(QStringLiteral("follow"))) {
            const auto reply = wait<pkg::Job>([&](auto done) { service_.fetch_job(id, done); });
            if (!reply.ok()) {
                return report(out_, reply);
            }
            return follow(id);
        }
        const auto reply = wait<pkg::Job>([&](auto done) { service_.fetch_job(id, done); });
        if (!reply.ok()) {
            return report(out_, reply);
        }
        out_.document(reply.value.to_json());
        QVector<QStringList> rows;
        for (int i = 0; i < reply.value.items.size(); ++i) {
            const auto& item = reply.value.items[i];
            rows.push_back(
                {QString::number(i), item.id, pkg::action_word(item.action), item_line(item)});
            if (const QString hint = pkg::reason_hint(item, ctx_.guest_user); !hint.isEmpty()) {
                rows.last().last() += QStringLiteral(" · ") + hint;
            }
        }
        out_.table({QStringLiteral("ITEM"), QStringLiteral("ID"), QStringLiteral("ACTION"),
                    QStringLiteral("STATE")},
                   rows,
                   QStringLiteral("lsw pkg log %1 <item> for an item's winget output").arg(id));
        return ExitCode::Done;
    }
    const auto reply = wait<QVector<pkg::Job>>([&](auto done) { service_.refresh_jobs(done); });
    if (!reply.ok()) {
        return report(out_, reply);
    }
    if (inv_.flag(QStringLiteral("follow"))) {
        for (const auto& job : reply.value) {
            if (job.running()) {
                return follow(job.id);
            }
        }
        out_.note(QStringLiteral("No job is running."));
    }
    json doc = json::array();
    QVector<QStringList> rows;
    for (const auto& job : reply.value) {
        doc.push_back(job.to_json());
        rows.push_back({job.id,
                        job.started_at.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm")),
                        job.origin, job_state(job), job_title(job)});
    }
    out_.document(doc);
    out_.table({QStringLiteral("JOB"), QStringLiteral("STARTED"), QStringLiteral("FROM"),
                QStringLiteral("STATE"), QStringLiteral("ITEMS")},
               rows);
    return ExitCode::Done;
}

ExitCode Session::log() {
    if (const ExitCode code = connect(); code != ExitCode::Done) {
        return code;
    }
    const QString id = inv_.args.first();
    const auto job = wait<pkg::Job>([&](auto done) { service_.fetch_job(id, done); });
    if (!job.ok()) {
        return report(out_, job);
    }
    int item = -1;
    if (inv_.args.size() > 1) {
        bool ok = false;
        item = inv_.args[1].toInt(&ok);
        if (!ok || item < 0 || item >= job.value.items.size()) {
            out_.error(QStringLiteral("job %1 has no item %2").arg(id, inv_.args[1]),
                       QStringLiteral("lsw pkg jobs %1 lists them.").arg(id));
            return ExitCode::NoMatch;
        }
    } else {
        for (int i = 0; i < job.value.items.size(); ++i) {
            if (job.value.items[i].active()) {
                item = i;
                break;
            }
            if (job.value.items[i].finished()) {
                item = i;
            }
        }
        item = std::max(item, 0);
    }
    const bool keep = inv_.flag(QStringLiteral("follow"));
    qint64 offset = 0;
    QString all;
    for (;;) {
        const auto chunk =
            wait<pkg::LogChunk>([&](auto done) { service_.job_log(id, item, offset, done); });
        if (!chunk.ok()) {
            return report(out_, chunk);
        }
        if (!out_.json()) {
            out_.raw(chunk.value.text);
        }
        all += chunk.value.text;
        offset = chunk.value.next_offset;
        if (chunk.value.done || !keep) {
            break;
        }
        QEventLoop pause;
        QTimer::singleShot(1000, &pause, &QEventLoop::quit);
        pause.exec();
    }
    out_.document({{"job", id.toStdString()}, {"item", item}, {"text", all.toStdString()}});
    return ExitCode::Done;
}

ExitCode Session::cancel() {
    if (const ExitCode code = connect(); code != ExitCode::Done) {
        return code;
    }
    std::optional<int> item;
    if (inv_.args.size() > 1) {
        bool ok = false;
        item = inv_.args[1].toInt(&ok);
        if (!ok) {
            out_.error(QStringLiteral("%1 is not an item number").arg(inv_.args[1]));
            return ExitCode::Usage;
        }
    }
    const auto reply =
        wait<bool>([&](auto done) { service_.cancel(inv_.args.first(), item, done); });
    if (reply.ok()) {
        out_.document({{"ok", true}});
        out_.line(item ? QStringLiteral("Item %1 is cancelled.").arg(*item)
                       : QStringLiteral("Whatever had not finished is cancelled."));
    }
    return report(out_, reply);
}

ExitCode Session::retry() {
    QVector<int> items;
    for (int i = 1; i < inv_.args.size(); ++i) {
        bool ok = false;
        items << inv_.args[i].toInt(&ok);
        if (!ok) {
            out_.error(QStringLiteral("%1 is not an item number").arg(inv_.args[i]));
            return ExitCode::Usage;
        }
    }
    std::optional<pkg::Scope> scope;
    if (const QString word = inv_.value(QStringLiteral("scope")); !word.isEmpty()) {
        scope = pkg::scope_from(word);
        if (!scope) {
            out_.error(QStringLiteral("--scope takes user or machine, not %1").arg(word));
            return ExitCode::Usage;
        }
    }
    if (const ExitCode code = connect(); code != ExitCode::Done) {
        return code;
    }
    return started(
        wait<QString>([&](auto done) { service_.retry(inv_.args.first(), items, scope, done); }));
}

ExitCode Session::pack_list() {
    const auto packs = service_.packs().all();
    out_.document(PackagesService::packs_json(packs));
    QVector<QStringList> rows;
    for (const auto& pack : packs) {
        rows.push_back({pack.name, QString::number(pack.packages.size()), pack.description});
    }
    out_.table({QStringLiteral("PACK"), QStringLiteral("PACKAGES"), QStringLiteral("DESCRIPTION")},
               rows,
               packs.isEmpty()
                   ? QStringLiteral("no packs yet: lsw pkg pack new, pack import, or pack export "
                                    "--installed makes one; they live in %1")
                         .arg(service_.packs().dir())
                   : QStringLiteral("in %1").arg(service_.packs().dir()));
    return ExitCode::Done;
}

ExitCode Session::pack_show() {
    const auto pack = service_.packs().find(inv_.args.first());
    if (!pack) {
        out_.error(QStringLiteral("no pack is named %1").arg(inv_.args.first()),
                   QStringLiteral("lsw pkg pack list shows them."));
        return ExitCode::NoMatch;
    }
    out_.document(pack->to_json());
    out_.line(pack->name, Tone::Bold);
    if (!pack->description.isEmpty()) {
        out_.line(pack->description, Tone::Faint);
    }
    QVector<QStringList> rows;
    for (const auto& ref : pack->packages) {
        const auto* entry = service_.catalog().find(ref.id);
        rows.push_back({ref.id, ref.version.isEmpty() ? QStringLiteral("latest") : ref.version,
                        ref.source.isEmpty() ? QStringLiteral("winget") : ref.source,
                        entry != nullptr ? entry->name : QString{}});
    }
    out_.table({QStringLiteral("ID"), QStringLiteral("VERSION"), QStringLiteral("SOURCE"),
                QStringLiteral("NAME")},
               rows);
    return ExitCode::Done;
}

ExitCode Session::pack_apply() {
    if (!service_.packs().find(inv_.args.first())) {
        out_.error(QStringLiteral("no pack is named %1").arg(inv_.args.first()));
        return ExitCode::NoMatch;
    }
    const auto scope = pkg::scope_from(inv_.value(QStringLiteral("scope")));
    if (!inv_.value(QStringLiteral("scope")).isEmpty() && !scope) {
        out_.error(QStringLiteral("--scope takes user or machine"));
        return ExitCode::Usage;
    }
    if (const ExitCode code = connect(); code != ExitCode::Done) {
        return code;
    }
    return started(wait<QString>([&](auto done) {
        service_.apply_pack(inv_.args.first(), scope.value_or(pkg::Scope::Default),
                            inv_.flag(QStringLiteral("interactive")), done);
    }));
}

ExitCode Session::pack_done(const PackagesService::Reply<pkg::Pack>& reply, const QString& what) {
    if (!reply.ok()) {
        return report(out_, reply);
    }
    out_.document(reply.value.to_json());
    out_.line(what.arg(reply.value.name).arg(reply.value.packages.size()));
    return ExitCode::Done;
}

ExitCode Session::pack_export() {
    const QString name = inv_.args.first();
    const QString file = inv_.args.size() > 1 ? inv_.args[1] : QString{};
    if (inv_.flag(QStringLiteral("installed"))) {
        if (const ExitCode code = connect(); code != ExitCode::Done) {
            return code;
        }
        out_.progress(QStringLiteral("Asking winget what is installed…"));
        const auto reply = wait<pkg::Pack>([&](auto done) {
            service_.save_installed_as_pack(name, inv_.value(QStringLiteral("description")), done);
        });
        if (const ExitCode code =
                pack_done(reply, QStringLiteral("Saved %1, %2 packages, from what is installed."));
            code != ExitCode::Done || file.isEmpty()) {
            return code;
        }
    }
    if (file.isEmpty() || file == QLatin1String("-")) {
        const auto pack = service_.packs().find(name);
        if (!pack) {
            out_.error(QStringLiteral("no pack is named %1").arg(name));
            return ExitCode::NoMatch;
        }
        out_.raw(QString::fromStdString(pack->to_json().dump(2)) + QLatin1Char('\n'));
        return ExitCode::Done;
    }
    const auto reply = service_.export_pack(name, QFileInfo(file).absoluteFilePath());
    if (reply.ok()) {
        out_.document({{"file", reply.value.toStdString()}});
        out_.line(QStringLiteral("Wrote %1.").arg(reply.value));
    }
    return report(out_, reply);
}

ExitCode Session::pack_import() {
    return pack_done(service_.import_pack(QFileInfo(inv_.args.first()).absoluteFilePath(),
                                          inv_.value(QStringLiteral("name"))),
                     QStringLiteral("Imported %1, %2 packages."));
}

ExitCode Session::pack_new() {
    pkg::Pack pack{inv_.args.first(), inv_.value(QStringLiteral("description")), {}};
    for (const auto& word : inv_.args.mid(1)) {
        const auto ref = pkg::PackRef::parse(word);
        if (!ref) {
            out_.error(QStringLiteral("%1 is not a package id").arg(word));
            return ExitCode::Usage;
        }
        pack.packages.push_back(*ref);
    }
    return pack_done(service_.create_pack(pack), QStringLiteral("Created %1, %2 packages."));
}

ExitCode Session::pack_add() {
    QVector<pkg::PackRef> refs;
    for (const auto& word : inv_.args.mid(1)) {
        const auto ref = pkg::PackRef::parse(word);
        if (!ref) {
            out_.error(QStringLiteral("%1 is not a package id").arg(word));
            return ExitCode::Usage;
        }
        refs.push_back(*ref);
    }
    return pack_done(service_.add_to_pack(inv_.args.first(), refs),
                     QStringLiteral("%1 has %2 packages."));
}

ExitCode Session::pack_remove() {
    return pack_done(service_.remove_from_pack(inv_.args.first(), inv_.args.mid(1)),
                     QStringLiteral("%1 has %2 packages."));
}

ExitCode Session::pack_delete() {
    if (!confirm(out_, inv_, QStringLiteral("Delete the pack %1?").arg(inv_.args.first()))) {
        return ExitCode::Failed;
    }
    const auto reply = service_.delete_pack(inv_.args.first());
    if (reply.ok()) {
        out_.document({{"ok", true}});
        out_.line(QStringLiteral("Deleted %1.").arg(inv_.args.first()));
    }
    return report(out_, reply);
}

ExitCode Session::pack_rename() {
    return pack_done(service_.rename_pack(inv_.args[0], inv_.args[1]),
                     QStringLiteral("Renamed to %1 (%2 packages)."));
}

ExitCode Session::pack_describe() {
    return pack_done(service_.describe_pack(inv_.args[0], inv_.args.mid(1).join(QLatin1Char(' '))),
                     QStringLiteral("%1 (%2 packages) has its new description."));
}

int Session::count_option(int fallback, bool* ok) const {
    *ok = true;
    const QString word = inv_.value(QStringLiteral("count"));
    if (word.isEmpty()) {
        return fallback;
    }
    const int count = word.toInt(ok);
    *ok = *ok && count > 0;
    return count;
}

ExitCode Session::browse() {
    PackagesService::BrowseQuery query;
    query.category = inv_.args.value(0);
    query.tag = inv_.value(QStringLiteral("tag"));
    query.publisher = inv_.value(QStringLiteral("publisher"));
    query.letter = inv_.value(QStringLiteral("letter"));
    query.query = inv_.value(QStringLiteral("search"));
    query.variants = inv_.flag(QStringLiteral("variants"));
    const QString sort = inv_.value(QStringLiteral("sort"));
    if (sort.isEmpty() || sort == QLatin1String("name")) {
        query.sort = PackagesService::Sort::Name;
    } else if (sort == QLatin1String("publisher")) {
        query.sort = PackagesService::Sort::Publisher;
    } else if (sort == QLatin1String("released")) {
        query.sort = PackagesService::Sort::Released;
    } else {
        out_.error(QStringLiteral("--sort takes name, publisher or released, not %1").arg(sort));
        return ExitCode::Usage;
    }
    bool ok = true;
    if (const QString page = inv_.value(QStringLiteral("page")); !page.isEmpty()) {
        query.page = page.toInt(&ok);
        if (!ok || query.page < 1) {
            out_.error(QStringLiteral("--page takes a number from 1"));
            return ExitCode::Usage;
        }
    }
    query.page_size = count_option(60, &ok);
    if (!ok) {
        out_.error(QStringLiteral("--count takes a number from 1"));
        return ExitCode::Usage;
    }
    if (query.sort == PackagesService::Sort::Released) {
        out_.progress(QStringLiteral("Reading each package's manifest for its release date…"));
    }
    const auto reply =
        wait<PackagesService::BrowsePage>([&](auto done) { service_.browse(query, done); });
    out_.progress_done();
    if (!reply.ok()) {
        return report(out_, reply);
    }
    const auto& page = reply.value;
    out_.document(page.to_json());
    QVector<QStringList> rows;
    for (const auto& row : page.rows) {
        QStringList cells{row.id,
                          row.builds > 0 ? QStringLiteral("%1 (+%2 builds)").arg(row.name).arg(row.builds)
                                         : row.name,
                          row.publisher, row.version};
        if (query.sort == PackagesService::Sort::Released) {
            cells << (row.release_date.isEmpty() ? QStringLiteral("-") : row.release_date);
        }
        rows.push_back(cells);
    }
    QStringList headers{QStringLiteral("ID"), QStringLiteral("NAME"), QStringLiteral("PUBLISHER"),
                        QStringLiteral("VERSION")};
    if (query.sort == PackagesService::Sort::Released) {
        headers << QStringLiteral("RELEASED");
    }
    QString foot = QStringLiteral("page %1 of %2 · %3 in %4")
                       .arg(page.page)
                       .arg(page.pages)
                       .arg(page.total)
                       .arg(page.title);
    if (page.page < page.pages) {
        foot += QStringLiteral(" · --page %1 for more").arg(page.page + 1);
    }
    out_.table(headers, rows, foot);
    return ExitCode::Done;
}

ExitCode Session::categories() {
    const auto reply =
        wait<QVector<PackagesService::Count>>([&](auto done) { service_.categories(done); });
    if (!reply.ok()) {
        return report(out_, reply);
    }
    json doc = json::array();
    QVector<QStringList> rows;
    for (const auto& category : reply.value) {
        doc.push_back(category.to_json());
        rows.push_back({category.key, category.name, QString::number(category.count)});
    }
    out_.document(doc);
    out_.table({QStringLiteral("KEY"), QStringLiteral("CATEGORY"), QStringLiteral("PACKAGES")},
               rows,
               QStringLiteral("made from winget's tags; a package can sit in several · lsw pkg "
                              "browse <key>"));
    return ExitCode::Done;
}

ExitCode Session::publishers() {
    bool ok = true;
    const int count = count_option(50, &ok);
    if (!ok) {
        out_.error(QStringLiteral("--count takes a number from 1"));
        return ExitCode::Usage;
    }
    const auto reply = wait<QVector<PackagesService::Count>>(
        [&](auto done) { service_.publishers(inv_.args.value(0), count, done); });
    if (!reply.ok()) {
        return report(out_, reply);
    }
    json doc = json::array();
    QVector<QStringList> rows;
    for (const auto& publisher : reply.value) {
        doc.push_back(publisher.to_json());
        rows.push_back({publisher.name, QString::number(publisher.count)});
    }
    out_.document(doc);
    out_.table({QStringLiteral("PUBLISHER"), QStringLiteral("PACKAGES")}, rows,
               QStringLiteral("lsw pkg browse --publisher <name>"));
    return ExitCode::Done;
}

ExitCode Session::tags() {
    bool ok = true;
    const int count = count_option(30, &ok);
    if (!ok) {
        out_.error(QStringLiteral("--count takes a number from 1"));
        return ExitCode::Usage;
    }
    const auto reply = wait<QVector<PackagesService::Count>>(
        [&](auto done) {
            service_.tags(inv_.args.value(0), count, inv_.flag(QStringLiteral("all-scripts")),
                          done);
        });
    if (!reply.ok()) {
        return report(out_, reply);
    }
    json doc = json::array();
    QVector<QStringList> rows;
    for (const auto& tag : reply.value) {
        doc.push_back(tag.to_json());
        rows.push_back({tag.name, QString::number(tag.count)});
    }
    out_.document(doc);
    out_.table({QStringLiteral("TAG"), QStringLiteral("PACKAGES")}, rows,
               QStringLiteral("lsw pkg browse [<category>] --tag <tag>"));
    return ExitCode::Done;
}

ExitCode Session::logo() {
    const QString id = inv_.args.first();
    const auto reply = wait<QByteArray>(
        [&](auto done) { service_.logo(id, inv_.value(QStringLiteral("source")), done); });
    if (!reply.ok()) {
        return report(out_, reply);
    }
    if (reply.value.isEmpty()) {
        out_.error(QStringLiteral("%1 has no logo LSW can show").arg(id),
                   service_.third_party_logos()
                       ? QString{}
                       : QStringLiteral("Site icons are off: lsw pkg logos on."));
        if (out_.json()) {
            out_.document({{"id", id.toStdString()}, {"file", nullptr}});
        }
        return ExitCode::NoMatch;
    }
    QByteArray format;
    {
        QBuffer buffer;
        buffer.setData(reply.value);
        buffer.open(QIODevice::ReadOnly);
        format = QImageReader(&buffer).format();
    }
    QString file = inv_.args.value(1);
    if (file.isEmpty()) {
        file = pkg::PackStore::file_stem(id) + QLatin1Char('.') +
               (format.isEmpty() ? QStringLiteral("img") : QString::fromLatin1(format));
    }
    file = QFileInfo(file).absoluteFilePath();
    QSaveFile out(file);
    if (!out.open(QIODevice::WriteOnly) || out.write(reply.value) != reply.value.size() ||
        !out.commit()) {
        out_.error(QStringLiteral("could not write %1").arg(file));
        return ExitCode::Failed;
    }
    out_.document({{"id", id.toStdString()},
                   {"file", file.toStdString()},
                   {"format", format.toStdString()},
                   {"bytes", reply.value.size()}});
    out_.line(QStringLiteral("Wrote %1.").arg(file));
    return ExitCode::Done;
}

ExitCode Session::logos() {
    const QString word = inv_.args.value(0).toLower();
    if (word == QLatin1String("on") || word == QLatin1String("off")) {
        service_.set_third_party_logos(word == QLatin1String("on"));
    } else if (!word.isEmpty()) {
        out_.error(QStringLiteral("logos takes on or off, not %1").arg(word));
        return ExitCode::Usage;
    }
    const bool on = service_.third_party_logos();
    out_.document({{"third_party_logos", on}});
    out_.line(on ? QStringLiteral("Logos: a manifest's own icon, else its site's icon from "
                                  "Google's favicon service.")
                 : QStringLiteral("Logos: a manifest's own icon only; Google is not asked."));
    return ExitCode::Done;
}

OptionSpec opt(const char* name, const char* value, const char* help) {
    return {QString::fromLatin1(name), QString::fromLatin1(value), QString::fromUtf8(help)};
}

}  // namespace

PkgArea::PkgArea()
    : factory_([](Context& context) {
          auto service = std::make_unique<PackagesService>(
              context.guest.rpc(), QDir(context.config_dir).filePath(QStringLiteral("packs")),
              PackagesService::HostCatalog{context.cache_dir, context.web});
          service->use_settings(new config::ManagerSettings(service.get()));
          service->winget().set_wait_for_refresh(true);
          service->set_origin(QStringLiteral("cli"));
          service->set_user_name(context.guest_user);
          return service;
      }) {}

PkgArea::PkgArea(ServiceFactory factory) : factory_(std::move(factory)) {}

PkgArea::~PkgArea() = default;

QString PkgArea::name() const {
    return QStringLiteral("pkg");
}

QString PkgArea::summary() const {
    return QStringLiteral("Apps from winget: search and browse all of it, install, update, "
                          "packs");
}

QVector<CommandSpec> PkgArea::commands() const {
    const OptionSpec scope =
        opt("scope", "user|machine", "For one user without elevation, or for all users, elevated.");
    const OptionSpec interactive = opt("interactive", "", "Show the installers' own windows.");
    const OptionSpec detach =
        opt("detach", "", "Return once the job starts instead of following it.");
    return {
        {QStringLiteral("status"),
         {},
         QStringLiteral("Whether winget works in Windows, its version and sources, and why not."),
         {},
         0,
         0},
        {QStringLiteral("bootstrap"),
         {},
         QStringLiteral("Installs App Installer, which brings winget, from microsoft/winget-cli's "
                        "latest release."),
         {detach},
         0,
         0},
        {QStringLiteral("search"),
         QStringLiteral("<query>"),
         QStringLiteral("Searches LSW's catalog of Windows-only apps by name, id, publisher and "
                        "tag. --all also searches all of winget in its index on this computer; "
                        "both work with Windows off. --source msstore asks Windows for Store "
                        "apps."),
         {opt("category", "C",
              "Only this category of LSW's picks (Office, Creative, Gaming, Hardware, Cloud, "
              "Developer, Utilities)."),
          opt("all", "", "Also search all of winget."),
          opt("source", "winget|msstore", "With --all, only this source; msstore asks Windows."),
          opt("exact", "", "With --all, match the query exactly."),
          opt("count", "N", "With --all, at most N results from winget (50).")},
         0,
         -1},
        {QStringLiteral("browse"),
         QStringLiteral("[<category>]"),
         QStringLiteral("All of winget by category, tag, publisher or first letter, a page at a "
                        "time, from its index on this computer: what the manager's Browse "
                        "shows."),
         {opt("tag", "T", "Only packages with this tag."),
          opt("publisher", "P", "Only this publisher's packages (the id before its first dot)."),
          opt("letter", "L", "Only names starting with L, A to Z, or # for the rest."),
          opt("search", "Q", "Only packages matching Q, best matches first."),
          opt("sort", "name|publisher|released",
              "The order; released reads each manifest, so it takes at most 200 packages."),
          opt("page", "N", "Page N (1)."), opt("count", "N", "N packages a page (60)."),
          opt("variants", "", "Also list every language and installer build of a package on "
                              "its own line; without it a package's builds fold into it.")},
         0,
         1},
        {QStringLiteral("categories"),
         {},
         QStringLiteral("Browse's categories, made from winget's tags, with their counts."),
         {},
         0,
         0},
        {QStringLiteral("publishers"),
         QStringLiteral("[<filter>]"),
         QStringLiteral("winget's publishers with their package counts, most first."),
         {opt("count", "N", "At most N (50).")},
         0,
         1},
        {QStringLiteral("tags"),
         QStringLiteral("[<category>]"),
         QStringLiteral("The tags used most in a category, or in all of winget, spellings that "
                        "differ only by dashes counted as one; tags in another script than "
                        "English's are left out, though --tag still takes them."),
         {opt("count", "N", "At most N (30)."),
          opt("all-scripts", "", "Also list tags written in other scripts (浏览器).")},
         0,
         1},
        {QStringLiteral("logo"),
         QStringLiteral("<id> [<file>]"),
         QStringLiteral("Writes a package's logo as the manager shows it: the manifest's own "
                        "icon, or its site's icon when logos are on."),
         {opt("source", "winget|msstore", "The package's source; Store apps have no logo yet.")},
         1,
         2},
        {QStringLiteral("logos"),
         QStringLiteral("[on|off]"),
         QStringLiteral("Whether site icons are fetched from Google's favicon service, which "
                        "tells Google the sites of the packages you look at."),
         {},
         0,
         1},
        {QStringLiteral("show"),
         QStringLiteral("<id>"),
         QStringLiteral("Publisher, license, installer, scopes, dependencies, links, release "
                        "date, and, when Windows runs, whether and which version is installed. "
                        "Reads winget's manifest on this computer."),
         {opt("versions", "", "List every version winget has."),
          opt("source", "winget|msstore", "Look in this source.")},
         1,
         1},
        {QStringLiteral("install"),
         QStringLiteral("<id>[@version]..."),
         QStringLiteral("Queues the packages as one job in Windows and follows it until it ends. "
                        "One with an update is updated."),
         {scope, interactive, detach},
         1,
         -1},
        {QStringLiteral("list"),
         {},
         QStringLiteral("What winget sees installed."),
         {opt("upgradable", "", "Only those with an update."),
          opt("pinned", "", "Only pinned ones."),
          opt("all", "", "Add what Windows lists that winget can't match.")},
         0,
         0},
        {QStringLiteral("upgrade"),
         QStringLiteral("[<id>...|--all]"),
         QStringLiteral(
             "Updates the named packages, or every one with an update that is not pinned."),
         {opt("all", "", "Every package with an update that is not pinned."), scope, interactive,
          detach},
         0,
         -1},
        {QStringLiteral("uninstall"),
         QStringLiteral("<id>..."),
         QStringLiteral("Removes packages. Refuses LSW's own agent and drivers."),
         {detach},
         1,
         -1},
        {QStringLiteral("pin"),
         QStringLiteral("<id>"),
         QStringLiteral("Keeps a package at its version: upgrade --all and Update all skip it."),
         {opt("version", "V", "Pin to this version, not the installed one.")},
         1,
         1},
        {QStringLiteral("unpin"),
         QStringLiteral("<id>"),
         QStringLiteral("Lets upgrade --all update it again."),
         {},
         1,
         1},
        {QStringLiteral("jobs"),
         QStringLiteral("[<job>]"),
         QStringLiteral("Jobs from the manager and the CLI alike: the running ones and the last "
                        "finished ones, or one job's items."),
         {opt("follow", "", "Follow the job, or the running one, until it ends.")},
         0,
         1},
        {QStringLiteral("log"),
         QStringLiteral("<job> [<item>]"),
         QStringLiteral("An item's winget output; without an item, the running or last one."),
         {opt("follow", "", "Keep printing until the item ends.")},
         1,
         2},
        {QStringLiteral("cancel"),
         QStringLiteral("<job> [<item>]"),
         QStringLiteral("Cancels one item, or everything of the job not yet done."),
         {},
         1,
         2},
        {QStringLiteral("retry"),
         QStringLiteral("<job> [<item>...]"),
         QStringLiteral("Runs the failed items again, or the named ones; --scope user is the "
                        "manager's Retry as <user>."),
         {scope, detach},
         1,
         -1},
        {QStringLiteral("sources"),
         {},
         QStringLiteral("winget's index on this computer and winget's sources in Windows, and "
                        "when each was last refreshed."),
         {opt("refresh", "", "Refresh them first.")},
         0,
         0},
        {QStringLiteral("pack list"), {}, QStringLiteral("Your packs."), {}, 0, 0},
        {QStringLiteral("pack show"),
         QStringLiteral("<name>"),
         QStringLiteral("A pack's packages."),
         {},
         1,
         1},
        {QStringLiteral("pack apply"),
         QStringLiteral("<name>"),
         QStringLiteral("Installs whatever of a pack is missing, as one job."),
         {scope, interactive, detach},
         1,
         1},
        {QStringLiteral("pack export"),
         QStringLiteral("<name> [<file>|-]"),
         QStringLiteral("Writes a pack as LSW pack JSON to a file or stdout. --installed first "
                        "saves what is installed as that pack."),
         {opt("installed", "", "Save Installed as the pack <name> (Export as pack)."),
          opt("description", "D", "With --installed, the pack's description.")},
         1,
         2},
        {QStringLiteral("pack import"),
         QStringLiteral("<file>"),
         QStringLiteral("Takes an LSW pack, a winget export JSON, or a text file of package ids."),
         {opt("name", "N", "Name the pack N instead of after the file.")},
         1,
         1},
        {QStringLiteral("pack new"),
         QStringLiteral("<name> [<id>[@version]...]"),
         QStringLiteral("Creates a pack."),
         {opt("description", "D", "The pack's description.")},
         1,
         -1},
        {QStringLiteral("pack add"),
         QStringLiteral("<name> <id>[@version]..."),
         QStringLiteral("Adds packages to a pack."),
         {},
         2,
         -1},
        {QStringLiteral("pack remove"),
         QStringLiteral("<name> <id>..."),
         QStringLiteral("Removes packages from a pack."),
         {},
         2,
         -1},
        {QStringLiteral("pack rename"),
         QStringLiteral("<name> <new name>"),
         QStringLiteral("Renames a pack."),
         {},
         2,
         2},
        {QStringLiteral("pack describe"),
         QStringLiteral("<name> <description>"),
         QStringLiteral("Sets a pack's description."),
         {},
         2,
         -1},
        {QStringLiteral("pack delete"),
         QStringLiteral("<name>"),
         QStringLiteral("Deletes one of your packs."),
         {},
         1,
         1},
    };
}

ExitCode PkgArea::run(const Invocation& invocation, Context& context) {
    const auto service = factory_(context);
    Session session(invocation, context, *service);
    return session.run();
}

}  // namespace lsw::host::cli
