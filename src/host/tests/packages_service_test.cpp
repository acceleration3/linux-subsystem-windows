#include "fake_agent.hpp"
#include "fake_fetcher.hpp"
#include "lsw/host/link/agent_rpc_client.hpp"
#include "lsw/host/services/package_catalog.hpp"
#include "lsw/host/services/package_packs.hpp"
#include "lsw/host/services/package_request.hpp"
#include "lsw/host/services/packages_service.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QThread>
#include <algorithm>
#include <cstdio>
#include <functional>
#include <optional>

using lsw::host::link::AgentRpcClient;
using lsw::host::services::PackagesService;
namespace pkg = lsw::host::services::pkg;
using nlohmann::json;
using Verb = pkg::Request::Verb;

namespace {

int g_failures = 0;

void check(bool ok, const char* label) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", label);
    if (!ok) {
        ++g_failures;
    }
}

bool wait_for(const std::function<bool()>& done, int timeout_ms = 4000) {
    QElapsedTimer timer;
    timer.start();
    while (!done()) {
        if (timer.elapsed() > timeout_ms) {
            return false;
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
    }
    return true;
}

template<typename T>
std::optional<PackagesService::Reply<T>>
await(const std::function<void(PackagesService::Done<T>)>& start) {
    std::optional<PackagesService::Reply<T>> out;
    start([&](const PackagesService::Reply<T>& reply) { out = reply; });
    wait_for([&] { return out.has_value(); });
    return out;
}

json last(const FakeAgent& agent, const std::string& cmd) {
    const auto all = agent.requests();
    for (auto it = all.rbegin(); it != all.rend(); ++it) {
        if (it->first == cmd) {
            return it->second;
        }
    }
    return nullptr;
}

json job_json(const std::string& id, const std::string& finished, const json& items) {
    return {{"job", id},
            {"origin", "manager"},
            {"scope", nullptr},
            {"started_at", "2026-12-01T14:02:00Z"},
            {"finished_at", finished.empty() ? json(nullptr) : json(finished)},
            {"items", items}};
}

void catalog_tests() {
    const pkg::PackageCatalog catalog;
    check(catalog.entries().size() == 44, "the embedded catalog holds the design's 44 packages");
    check(catalog.categories().size() == 7, "seven categories");
    check(catalog.count(QStringLiteral("Hardware")) == 16, "Hardware has 16 packages");
    check(catalog.search(QStringLiteral("adobe")).size() == 2,
          "adobe matches Acrobat Reader and Creative Cloud");
    check(catalog.search(QStringLiteral("rgb usb"), QStringLiteral("Hardware")).size() >= 8,
          "every word of a query has to match");
    check(catalog.search(QStringLiteral("nothing-like-this")).isEmpty(), "no match is empty");
    const auto* synapse = catalog.find(QStringLiteral("RazerInc.RazerInstaller.Synapse4"));
    check(synapse != nullptr && synapse->site == QLatin1String("razer.com"),
          "Razer Synapse is winget's Synapse 4 id, with razer.com for its logo");
    check(catalog.find(QStringLiteral("RazerInc.RazerInstaller")) == nullptr &&
              catalog.find(QStringLiteral("Autodesk.DWGTrueView")) == nullptr,
          "no pick names an id winget no longer has");
    const auto* msi = catalog.find(QStringLiteral("MSI.MSICenter"));
    check(msi != nullptr && msi->site_logo,
          "MSI Center's manifest icon (OneDrive's) is passed over for its site's");
    check(pkg::PackageCatalog::monogram(QStringLiteral("Microsoft 365 Apps")) ==
              QStringLiteral("M3"),
          "monogram of two words");
    check(pkg::PackageCatalog::monogram(QStringLiteral("Notion")) == QStringLiteral("No"),
          "monogram of one word");
    check(catalog.find(QStringLiteral("logitech.ghub")) != nullptr, "find ignores case");
    check(catalog.category_of(QStringLiteral("hardware")) == QStringLiteral("Hardware"),
          "category words ignore case");
    check(catalog.category_of(QStringLiteral("cloud")) == QStringLiteral("Cloud and media"),
          "a category's first word names it");
}

void pack_tests() {
    QTemporaryDir dir;
    pkg::PackStore store(dir.path());
    check(store.all().isEmpty() && !store.find(QStringLiteral("rgb and peripherals")),
          "LSW ships no packs of its own");

    const QByteArray winget_export = R"({
        "$schema": "https://aka.ms/winget-packages.schema.2.0.json",
        "Sources": [
          {"SourceDetails": {"Name": "winget"}, "Packages": [
             {"PackageIdentifier": "Logitech.GHUB"}, {"PackageIdentifier": "Corsair.iCUE.5", "Version": "5.19"}]},
          {"SourceDetails": {"Name": "msstore"}, "Packages": [{"PackageIdentifier": "9NKSQGP7F2NH"}]}
        ]})";
    const auto from_export = pkg::PackStore::parse_import(winget_export, QStringLiteral("desk"));
    check(from_export && from_export->packages.size() == 3, "a winget export imports every id");
    check(from_export && from_export->packages[1].version == QStringLiteral("5.19"),
          "a winget export keeps versions");
    check(from_export && from_export->packages[2].source == QStringLiteral("msstore") &&
              from_export->packages[0].source.isEmpty(),
          "the source comes from SourceDetails.Name, winget being the default");

    const auto from_text = pkg::PackStore::parse_import(
        "# my desk\nLogitech.GHUB\n\nElgato.StreamDeck@6.8  # pinned\n", QStringLiteral("t"));
    check(from_text && from_text->packages.size() == 2 &&
              from_text->packages[1].version == QStringLiteral("6.8"),
          "a text file of ids imports, with comments and versions");

    const auto from_lsw = pkg::PackStore::parse_import(
        R"({"name": "Work", "description": "d", "packages": [{"id": "Microsoft.Office"}]})",
        QStringLiteral("x"));
    check(from_lsw && from_lsw->name == QStringLiteral("Work"), "an LSW pack keeps its name");
    QString error;
    check(!pkg::PackStore::parse_import("{\"foo\": 1}", QStringLiteral("x"), &error) &&
              !error.isEmpty(),
          "anything else is refused with a reason");

    check(store.save(*from_export, &error), "a pack saves");
    check(QFile::exists(QDir(dir.path()).filePath(QStringLiteral("desk.json"))),
          "it lands in <dir>/<name>.json");
    check(store.user().size() == 1 && store.all().size() == 1, "your packs are all the packs");
    {
        QFile saved(QDir(dir.path()).filePath(QStringLiteral("desk.json")));
        check(saved.open(QIODevice::ReadOnly) && saved.readAll().contains("\"version\": 1"),
              "pack files carry version 1");
    }
    const auto future = pkg::PackStore::parse_import(
        R"({"version": 7, "name": "F", "packages": [{"id": "A.B", "extra": true}], "more": {}})",
        QStringLiteral("x"));
    check(future && future->packages.size() == 1, "unknown fields are ignored");
    check(store.save({QStringLiteral("Creative"), {}, {{QStringLiteral("A.B"), {}, {}}}}, &error) &&
              store.remove(QStringLiteral("Creative"), &error),
          "the old starter packs' names are free for your packs");
    {
        // A pack file written by the first Packages build: its fields keep their meaning.
        QFile old(QDir(dir.path()).filePath(QStringLiteral("old.json")));
        check(old.open(QIODevice::WriteOnly) &&
                  old.write(R"({"version": 1, "name": "Old", "description": "kept",
                             "starter": true,
                             "packages": [{"id": "Logitech.GHUB", "version": "2024.9"},
                                          {"id": "9NKSQGP7F2NH", "source": "msstore"}]})") > 0,
              "an older pack file is written");
        old.close();
        const auto read = store.find(QStringLiteral("old"));
        check(read && read->description == QStringLiteral("kept") && read->packages.size() == 2 &&
                  read->packages[0].version == QStringLiteral("2024.9") &&
                  read->packages[1].source == QStringLiteral("msstore"),
              "an older pack file reads as before");
        check(store.remove(QStringLiteral("Old"), &error), "and deletes");
    }
    check(store.rename(QStringLiteral("desk"), QStringLiteral("Desk setup"), &error) &&
              store.find(QStringLiteral("Desk setup")).has_value() &&
              !store.find(QStringLiteral("desk")).has_value(),
          "a pack renames");
    check(store.remove(QStringLiteral("Desk setup"), &error) && store.user().isEmpty(),
          "a pack deletes");
}

void item_tests() {
    const json old_item = {{"id", "Spotify.Spotify"},
                           {"name", "Spotify"},
                           {"action", "install"},
                           {"state", "failed"},
                           {"message", "the installer refuses to run elevated"}};
    const auto from_old = pkg::Item::from_json(old_item);
    check(from_old.reason.isEmpty() && !from_old.started_at.isValid() &&
              !from_old.bytes_per_second && from_old.refused_elevation(),
          "an old agent's item lacks the new fields, and elevation falls back to its text");

    json item = {{"id", "Spotify.Spotify"},
                 {"name", "Spotify"},
                 {"action", "install"},
                 {"state", "failed"},
                 {"reason", "refuses_elevation"},
                 {"message", "Der Installer verweigert die Ausführung als Administrator"},
                 {"started_at", "2026-12-01T14:00:00Z"},
                 {"finished_at", "2026-12-01T14:00:52Z"},
                 {"future_field", 7}};
    const auto refused = pkg::Item::from_json(item);
    check(refused.refused_elevation(), "reason refuses_elevation decides, whatever the language");
    check(pkg::reason_hint(refused, QStringLiteral("lsw")).contains("retry it as lsw"),
          "with a hint naming the user");
    check(pkg::reason_hint(refused, QStringLiteral("lsw")).contains("install"),
          "an install's hint says install");
    {
        json removal = item;
        removal["action"] = "uninstall";
        const QString hint = pkg::reason_hint(pkg::Item::from_json(removal), QStringLiteral("lsw"));
        check(hint.contains("uninstall") && !hint.contains("to install") &&
                  hint.contains("retry it as lsw"),
              "an uninstall's hint says uninstall");
        removal["action"] = "upgrade";
        check(pkg::reason_hint(pkg::Item::from_json(removal)).contains("upgrade"),
              "an upgrade's hint says upgrade");
    }
    {
        const auto mine = pkg::Installed::from_json(
            {{"id", "jqlang.jq"}, {"installed", "1.7"}, {"source", "winget"}, {"scope", "user"}});
        const auto odd = pkg::Installed::from_json({{"id", "x"}, {"scope", "everyone"}});
        check(mine.scope == QStringLiteral("user") && odd.scope.isEmpty() &&
                  mine.to_json().value("scope", "") == "user" && !odd.to_json().contains("scope"),
              "an installed package's scope reads when Windows gives it");
        pkg::Op op{
            pkg::Action::Uninstall, QStringLiteral("jqlang.jq"), {}, {}, QStringLiteral("user")};
        check(op.to_json().value("scope", "") == "user", "an uninstall op carries it");
        op.action = pkg::Action::Install;
        check(!op.to_json().contains("scope"), "an install op does not");
    }
    item["reason"] = "in_use";
    check(!pkg::Item::from_json(item).refused_elevation(),
          "another reason is not elevation, even if the text mentions it");
    check(pkg::reason_hint(pkg::Item::from_json(item)) == "Close Spotify in Windows and retry.",
          "in_use names the app to close");

    const json done = {{"id", "Logitech.GHUB"},
                       {"name", "Logitech G HUB"},
                       {"action", "install"},
                       {"version", "2024.9"},
                       {"state", "done"},
                       {"started_at", "2026-12-01T14:00:00Z"},
                       {"finished_at", "2026-12-01T14:00:52Z"}};
    const auto installed = pkg::Item::from_json(done);
    check(installed.seconds() == 52 && pkg::item_status(installed) == "Installed 2024.9 in 52 s",
          "a done item says how long it took");
    check(pkg::format_duration(72) == "1 min 12 s" && pkg::format_duration(3720) == "1 h 2 min",
          "durations read like the design");

    const json downloading = {{"id", "Adobe.CreativeCloud"}, {"action", "install"},
                              {"version", "6.4.0.361"},      {"state", "downloading"},
                              {"bytes", 291000000},          {"total_bytes", 469000000},
                              {"bytes_per_second", 24000000}};
    const auto moving = pkg::Item::from_json(downloading);
    check(pkg::item_progress(moving) == QStringLiteral("291 of 469 MB · 24 MB/s"),
          "progress shows the bytes and the speed");
    check(pkg::format_speed(9'800'000) == "9.8 MB/s" && pkg::format_speed(512'000) == "512 kB/s",
          "speeds read like the design");
    const json body = moving.to_json();
    check(body["bytes_per_second"] == 24000000 && body.contains("reason") &&
              body.contains("started_at") && body["status"] == "Downloading 6.4.0.361",
          "the JSON carries the new fields and the status line");

    for (const char* word : {"up_to_date", "already_installed"}) {
        json calm = done;
        calm["reason"] = word;
        const auto nothing = pkg::Item::from_json(calm);
        check(nothing.nothing_to_do() && pkg::item_status(nothing).startsWith("Already") &&
                  pkg::reason_hint(nothing).isEmpty(),
              (std::string{"reason "} + word + " reads as success, not failure").c_str());
    }
    for (const char* word :
         {"pinned", "no_network", "disk_full", "not_found", "agent_restarted",
          "no_applicable_installer", "download_failed", "hash_mismatch", "blocked_by_policy",
          "installer_failed", "winget_failed", "winget_missing", "no_user", "start_failed",
          "self_guard", "restart_needed"}) {
        json failed = item;
        failed["reason"] = word;
        check(!pkg::reason_hint(pkg::Item::from_json(failed)).isEmpty(),
              (std::string{"reason "} + word + " has a hint").c_str());
    }
    json pinned = item;
    pinned["reason"] = "pinned";
    check(pkg::reason_hint(pkg::Item::from_json(pinned)).contains("unpin it first"),
          "pinned says to unpin it first");
    check(pkg::PackStore::file_stem(QStringLiteral("Büro 仕事")) == QStringLiteral("büro-仕事"),
          "pack file names keep letters of any language");
}

void request_tests() {
    QString error;
    pkg::Request::CliInput input;
    input.positional = {QStringLiteral("Microsoft.Office"), QStringLiteral("Logitech.GHUB@2024.9")};
    input.scope = QStringLiteral("machine");
    input.interactive = true;
    const auto install = pkg::Request::from_cli(Verb::Install, input, &error);
    check(install && install->refs.size() == 2 && install->refs[1].version == "2024.9",
          "install parses ids and @versions");
    check(install && install->command_line() ==
                         QStringLiteral("lsw pkg install Microsoft.Office "
                                        "Logitech.GHUB@2024.9 --scope machine --interactive"),
          "words() gives the CLI's own syntax back");
    input = {};
    input.all = true;
    const auto upgrade_all = pkg::Request::from_cli(Verb::Upgrade, input, &error);
    check(upgrade_all && upgrade_all->command_line() == "lsw pkg upgrade --all", "upgrade --all");
    check(!pkg::Request::from_cli(Verb::Install, input, &error), "--all is for upgrade only");
    input = {};
    input.positional = {QStringLiteral("Corsair.iCUE.5")};
    input.version = QStringLiteral("5.19");
    const auto pin = pkg::Request::from_cli(Verb::Pin, input, &error);
    check(pin && pin->command_line() == "lsw pkg pin Corsair.iCUE.5 --version 5.19",
          "pin --version");
    input.scope = QStringLiteral("everyone");
    check(!pkg::Request::from_cli(Verb::Install, input, &error) && error.contains("--scope"),
          "a bad scope is refused");
    check(pkg::command_line({QStringLiteral("pack"), QStringLiteral("apply"),
                             QStringLiteral("Office and school")}) ==
              "lsw pkg pack apply 'Office and school'",
          "words with spaces are quoted for the shell");
}

void service_tests(QTemporaryDir& dir) {
    FakeAgent agent;
    std::atomic<int> list_calls{0};
    agent.on("pkg_status", [](const json& params) {
        return json{
            {"available", true},
            {"winget_version", "1.9.25200"},
            {"sources", json::array({{{"name", "winget"}, {"refreshed_at", "2026-12-01T14:00:00Z"}},
                                     {{"name", "msstore"}, {"refreshed_at", nullptr}}})},
            {"reason", nullptr},
            {"refreshed", params.value("refresh", false)}};
    });
    agent.on("pkg_list", [&](const json&) {
        ++list_calls;
        return json{{"packages", json::array({
                                     {{"id", "Adobe.CreativeCloud"},
                                      {"name", "Adobe Creative Cloud"},
                                      {"installed", "6.3.0.207"},
                                      {"available", "6.4.0.361"},
                                      {"source", "winget"},
                                      {"pinned", nullptr},
                                      {"managed", true}},
                                     {{"id", "Corsair.iCUE.5"},
                                      {"name", "Corsair iCUE 5"},
                                      {"installed", "5.19"},
                                      {"available", "5.21"},
                                      {"source", "winget"},
                                      {"pinned", {{"version", "5.19"}}},
                                      {"managed", true}},
                                     {{"id", "Microsoft.Teams"},
                                      {"name", "Microsoft Teams"},
                                      {"installed", "24335.206"},
                                      {"available", nullptr},
                                      {"source", "winget"},
                                      {"pinned", nullptr},
                                      {"managed", true}},
                                     {{"id", "ARP\\Machine\\X64\\LSW Agent"},
                                      {"name", "LSW guest agent"},
                                      {"installed", "0.3.3"},
                                      {"available", nullptr},
                                      {"source", nullptr},
                                      {"pinned", nullptr},
                                      {"managed", false}},
                                 })}};
    });
    agent.on("pkg_search", [](const json& params) {
        if (params.value("query", std::string{}) == "zzz") {
            return json{{"results", json::array()}};
        }
        return json{{"results", json::array({{{"id", "Mozilla.Firefox"},
                                              {"name", "Firefox"},
                                              {"version", "133.0"},
                                              {"source", "winget"},
                                              {"match", "name"}}})}};
    });
    agent.on("pkg_show", [](const json& params) {
        return json{
            {"id", params.value("id", std::string{})},
            {"name", "Adobe Creative Cloud"},
            {"publisher", "Adobe"},
            {"version", "6.4.0.361"},
            {"architectures", {"x64"}},
            {"scopes", {"machine"}},
            {"requires_elevation", true},
            {"dependencies",
             json::array({{{"id", "Microsoft.VCRedist.2015+.x64"}, {"installed", true}}})},
            {"versions",
             params.value("versions", false) ? json{"6.4.0.361", "6.3.0.207"} : json::array()},
            {"installed", {{"version", "6.3.0.207"}, {"scope", "machine"}, {"source", "winget"}}},
            {"pinned", nullptr}};
    });
    int next_job = 0;
    agent.on("pkg_start",
             [&](const json&) { return json{{"job", "j" + std::to_string(++next_job)}}; });
    agent.on("pkg_jobs", [](const json& params) {
        const std::string id = params.value("job", std::string{"j1"});
        return json{{"jobs", json::array({job_json(
                                 id, "2026-12-01T14:05:00Z",
                                 json::array({{{"id", "Spotify.Spotify"},
                                               {"name", "Spotify"},
                                               {"action", "install"},
                                               {"version", nullptr},
                                               {"state", "failed"},
                                               {"bytes", nullptr},
                                               {"total_bytes", nullptr},
                                               {"message", "The installer refuses to run elevated"},
                                               {"exit_code", 1},
                                               {"hresult", nullptr}},
                                              {{"id", "Logitech.GHUB"},
                                               {"name", "Logitech G HUB"},
                                               {"action", "install"},
                                               {"version", "2024.9"},
                                               {"state", "done"},
                                               {"bytes", 10},
                                               {"total_bytes", 10},
                                               {"message", nullptr},
                                               {"exit_code", 0},
                                               {"hresult", nullptr}}}))})}};
    });
    agent.on("pkg_job_log", [](const json& params) {
        return json{{"text", "Found Spotify\n"},
                    {"next_offset", params.value("offset", 0) + 14},
                    {"done", true}};
    });
    agent.on("pkg_cancel", [](const json&) { return json::object(); });
    agent.on("pkg_pin", [](const json&) { return json::object(); });
    agent.on("pkg_bootstrap", [](const json&) { return json{{"job", "boot"}}; });

    AgentRpcClient rpc;
    PackagesService service(
        rpc, QDir(dir.path()).filePath(QStringLiteral("packs")),
        PackagesService::HostCatalog{QDir(dir.path()).filePath(QStringLiteral("cache-packs")),
                                     std::make_shared<FakeFetcher>()});

    {
        auto reply = await<pkg::Status>([&](auto done) { service.refresh_status(done); });
        check(reply && reply->failure == PackagesService::Failure::Offline,
              "with Windows off every call is refused as offline");
        bool started = false;
        QObject::connect(&service, &PackagesService::start_windows_requested,
                         [&] { started = true; });
        service.add_to_queue({QStringLiteral("Logitech.GHUB"), {}, {}});
        service.run_queue();
        check(started && service.queue_waits_for_windows(),
              "installing the queue with Windows off asks for Windows and keeps the queue");
    }

    rpc.set_target(1, agent.port());
    service.set_online(true);
    check(wait_for([&] { return service.status().available && service.installed_loaded(); }),
          "coming online reads the status and the installed list");
    check(wait_for([&] { return agent.count("pkg_start") == 1; }),
          "the queue kept while Windows was off runs once it answers");
    check(wait_for([&] { return service.queue().isEmpty(); }), "and empties");
    check(service.status().winget_version == "1.9.25200" && service.status().sources.size() == 2,
          "status carries the version and sources");
    check(service.update_count() == 1 && service.pinned_count() == 1 &&
              service.unmanaged_count() == 1 && service.managed_count() == 3,
          "counts: one update, one held by a pin, one not from winget");

    auto sources = await<pkg::Status>([&](auto done) { service.refresh_sources(done); });
    check(sources && sources->ok() && last(agent, "pkg_status").value("refresh", false),
          "refreshing the sources asks pkg_status to refresh");

    auto hits = await<QVector<pkg::SearchHit>>([&](auto done) {
        service.search({QStringLiteral("fire"), QStringLiteral("winget"), true, 20}, done);
    });
    check(hits && hits->ok() && hits->value.size() == 1, "live search returns winget's hits");
    const json search = last(agent, "pkg_search");
    check(search["query"] == "fire" && search["source"] == "winget" && search["exact"] == true &&
              search["count"] == 20,
          "search sends query, source, exact and count");
    hits = await<QVector<pkg::SearchHit>>(
        [&](auto done) { service.search({QStringLiteral("zzz"), {}, false, 50}, done); });
    check(hits && hits->failure == PackagesService::Failure::NoMatch, "no hit is NoMatch");

    auto details = await<pkg::Details>(
        [&](auto done) { service.show(QStringLiteral("Adobe.CreativeCloud"), {}, true, done); });
    check(details && details->ok() && details->value.versions.size() == 2 &&
              details->value.installed && details->value.requires_elevation.value_or(false) &&
              details->value.dependencies.size() == 1,
          "show reads versions, installed, elevation and dependencies");
    check(last(agent, "pkg_show")["versions"] == true, "show --versions asks for versions");

    pkg::Request request;
    request.refs = {{QStringLiteral("Adobe.CreativeCloud"), {}, {}},
                    {QStringLiteral("Microsoft.Office"), {}, {}}};
    request.scope = pkg::Scope::Machine;
    auto job = await<QString>([&](auto done) { service.run(request, done); });
    const json start = last(agent, "pkg_start");
    check(job && job->ok() && !job->value.isEmpty(), "install starts a job");
    check(start["ops"][0]["action"] == "upgrade" && start["ops"][1]["action"] == "install",
          "installing what has an update upgrades it, the rest installs");
    check(start["scope"] == "machine" && start["origin"] == "manager" &&
              !start.contains("interactive"),
          "scope and origin go along");

    request = {};
    request.verb = Verb::Uninstall;
    request.refs = {{QStringLiteral("Apple.iTunes"), {}, {}}};
    job = await<QString>([&](auto done) { service.run(request, done); });
    check(job && job->failure == PackagesService::Failure::NoMatch &&
              job->error.contains("not installed"),
          "uninstalling what is not installed is NoMatch");
    request.refs = {{QStringLiteral("ARP\\Machine\\X64\\LSW Agent"), {}, {}}};
    job = await<QString>([&](auto done) { service.run(request, done); });
    check(job && job->failure == PackagesService::Failure::Invalid, "LSW's own agent is refused");
    request.refs = {{QStringLiteral("Microsoft.Teams"), {}, {}}};
    job = await<QString>([&](auto done) { service.run(request, done); });
    check(job && job->ok() && last(agent, "pkg_start")["ops"][0]["action"] == "uninstall",
          "uninstall starts a job");

    request = {};
    request.verb = Verb::Upgrade;
    request.all = true;
    job = await<QString>([&](auto done) { service.run(request, done); });
    check(job && job->ok() && last(agent, "pkg_start")["ops"][0]["id"] == "*",
          "upgrade --all sends id *");

    request = {};
    request.verb = Verb::Pin;
    request.refs = {{QStringLiteral("Corsair.iCUE.5"), QStringLiteral("5.19"), {}}};
    job = await<QString>([&](auto done) { service.run(request, done); });
    check(job && job->ok() && last(agent, "pkg_pin")["version"] == "5.19", "pin sends the version");
    request.verb = Verb::Unpin;
    job = await<QString>([&](auto done) { service.run(request, done); });
    check(job && job->ok() && last(agent, "pkg_pin")["remove"] == true, "unpin removes the pin");

    job = await<QString>(
        [&](auto done) { service.retry(QStringLiteral("j1"), {}, pkg::Scope::User, done); });
    const json retry = last(agent, "pkg_start");
    check(job && job->ok() && retry["ops"].size() == 1 &&
              retry["ops"][0]["id"] == "Spotify.Spotify" && retry["scope"] == "user",
          "retry re-runs the failed items, as the user when asked");
    const pkg::Job* known = service.job(QStringLiteral("j1"));
    check(known != nullptr && known->items[0].refused_elevation(),
          "an item that refused elevation is recognised");

    auto cancelled = await<bool>([&](auto done) { service.cancel(QStringLiteral("j1"), 1, done); });
    check(cancelled && cancelled->ok() && last(agent, "pkg_cancel")["item"] == 1,
          "cancel sends the item");
    auto log =
        await<pkg::LogChunk>([&](auto done) { service.job_log(QStringLiteral("j1"), 0, 5, done); });
    check(log && log->ok() && log->value.next_offset == 19 && log->value.done,
          "job_log reads a chunk from the offset");
    auto boot = await<QString>([&](auto done) { service.bootstrap(done); });
    check(boot && boot->value == "boot", "bootstrap returns its job");

    int finished = 0;
    QObject::connect(&service, &PackagesService::job_finished, [&] { ++finished; });
    const int lists = list_calls.load();
    check(wait_for([&] { return agent.connected(); }), "the agent has a connection to push on");
    json live_event = job_json("live", "",
                               json::array({{{"id", "Logitech.GHUB"},
                                             {"name", "Logitech G HUB"},
                                             {"action", "install"},
                                             {"state", "downloading"},
                                             {"bytes", 50},
                                             {"total_bytes", 100}}}));
    live_event["event"] = "pkg.job";
    agent.push_event(live_event);
    check(wait_for([&] { return service.job(QStringLiteral("live")) != nullptr; }),
          "a pkg.job event with the job at the top level adds the job");
    check(service.job(QStringLiteral("live"))->items[0].bytes.value_or(0) == 50,
          "with its progress");
    check(service.jobs().first().id == "live", "running jobs come first");
    json done_event = job_json("live", "2026-12-01T14:06:00Z",
                               json::array({{{"id", "Logitech.GHUB"},
                                             {"name", "Logitech G HUB"},
                                             {"action", "install"},
                                             {"state", "done"}}}));
    done_event["event"] = "pkg.job";
    agent.push_event(done_event);
    check(wait_for([&] { return finished == 1; }), "the job's end is signalled");
    check(wait_for([&] { return list_calls.load() > lists; }), "and the installed list refreshes");

    auto saved = await<pkg::Pack>([&](auto done) {
        service.save_installed_as_pack(QStringLiteral("Work laptop"), QStringLiteral("d"), done);
    });
    check(saved && saved->ok() && saved->value.packages.size() == 3 &&
              saved->value.packages[1].version == "5.19",
          "export --installed saves what winget manages, pins kept, LSW's own left out");
    auto added = service.add_to_pack(QStringLiteral("Work laptop"),
                                     {{QStringLiteral("Microsoft.Office"), {}, {}}});
    check(added.ok() && added.value.packages.size() == 4, "pack add");
    auto removed = service.remove_from_pack(QStringLiteral("Work laptop"),
                                            {QStringLiteral("Microsoft.Teams")});
    check(removed.ok() && removed.value.packages.size() == 3, "pack remove");
    const auto state = service.pack_state(removed.value);
    check(state.installed == 2 && state.missing.size() == 1, "pack state counts what is missing");
    const int starts = agent.count("pkg_start");
    job = await<QString>([&](auto done) {
        service.apply_pack(QStringLiteral("Work laptop"), pkg::Scope::Default, false, done);
    });
    const json apply = last(agent, "pkg_start");
    check(job && job->ok() && agent.count("pkg_start") == starts + 1 && apply["ops"].size() == 1 &&
              apply["ops"][0]["id"] == "Microsoft.Office",
          "apply installs only what the pack misses");
    const QString exported = QDir(dir.path()).filePath(QStringLiteral("out.json"));
    check(service.export_pack(QStringLiteral("Work laptop"), exported).ok() &&
              service.import_pack(exported).value.name == QStringLiteral("Work laptop (2)"),
          "export writes the LSW format and import takes it back under a free name");
    check(service.rename_pack(QStringLiteral("Work laptop (2)"), QStringLiteral("Spare")).ok() &&
              service.delete_pack(QStringLiteral("Spare")).ok(),
          "rename and delete");
    check(service.save_queue_as_pack(QStringLiteral("Empty"), {}).failure ==
              PackagesService::Failure::Invalid,
          "an empty queue is not a pack");
}

void old_agent_tests(QTemporaryDir& dir) {
    FakeAgent agent;
    agent.on("system_info", [](const json&) { return json{{"agent_version", "0.3.3"}}; });
    AgentRpcClient rpc;
    rpc.set_target(1, agent.port());
    PackagesService service(
        rpc, QDir(dir.path()).filePath(QStringLiteral("old")),
        PackagesService::HostCatalog{QDir(dir.path()).filePath(QStringLiteral("cache-old")),
                                     std::make_shared<FakeFetcher>()});
    service.set_online(true);
    check(wait_for([&] { return service.status().too_old; }),
          "an agent that does not know pkg_status is seen as too old");
    check(service.status().reason == pkg::Status::kTooOld && !service.status().available,
          "with one clear reason");
    check(!service.installed_loaded() && agent.count("pkg_list") == 0,
          "nothing else is asked of it");
    auto reply = await<QString>([&](auto done) {
        pkg::Request request;
        request.refs = {{QStringLiteral("Logitech.GHUB"), {}, {}}};
        service.run(request, done);
    });
    check(reply && reply->failure == PackagesService::Failure::TooOld &&
              agent.count("pkg_start") == 0,
          "later calls fail as too old at once");
    auto status = await<pkg::Status>([&](auto done) { service.refresh_status(done); });
    check(status && status->failure == PackagesService::Failure::TooOld,
          "refreshing the status asks again and still finds it too old");
    service.set_online(false);
    check(!service.status().too_old,
          "the agent going away forgets the verdict, for the updated one");
}

}  // namespace

QString fixture(const QString& name) {
    return QDir(QStringLiteral(LSW_WINGET_FIXTURES)).filePath(name);
}

QByteArray fixture_bytes(const QString& name) {
    QFile file(fixture(name));
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

QByteArray tiny_png() {
    // An 1x1 PNG: enough for the logo cache, which keeps only what decodes as an image.
    return QByteArray::fromBase64("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQ"
                                  "DwAEhQGAhKmMIQAAAABJRU5ErkJggg==");
}

// A CDN that serves the 49-package fixture index, Everything's versionData and manifest, and
// voidtools.com's site icon.
std::shared_ptr<FakeFetcher> fixture_cdn() {
    auto web = std::make_shared<FakeFetcher>();
    const QString cdn = QStringLiteral("https://cdn.winget.microsoft.com/cache/");
    web->answer_file(cdn + QStringLiteral("source2.msix"), fixture(QStringLiteral("source2.msix")));
    web->answer_file(
        cdn + QStringLiteral("packages/voidtools.Everything/c8383de5/versionData.mszyml"),
        fixture(QStringLiteral("voidtools.Everything.versionData.mszyml")));
    web->answer_file(cdn + QStringLiteral("manifests/v/voidtools/Everything/1.4.1.1032/16cd"),
                     fixture(QStringLiteral("voidtools.Everything.manifest.yaml")));
    web->answer_file(
        cdn + QStringLiteral(
                  "packages/Mozilla.Firefox.DeveloperEdition/a5e25d3f/versionData.mszyml"),
        fixture(QStringLiteral("Mozilla.Firefox.DeveloperEdition.versionData.mszyml")));
    web->answer_file(cdn + QStringLiteral("manifests/m/Mozilla/Firefox/DeveloperEdition/162.0/3590"),
                     fixture(QStringLiteral("Mozilla.Firefox.DeveloperEdition.manifest.yaml")));
    lsw::host::services::winget::WebFetcher::Response icon;
    icon.status = 200;
    icon.body = tiny_png();
    web->answer(
        lsw::host::services::winget::PackageLogos::favicon_url(QStringLiteral("voidtools.com")),
        icon);
    return web;
}

void host_catalog_tests(QTemporaryDir& dir) {
    FakeAgent agent;
    agent.on("pkg_status", [](const json&) {
        return json{{"available", true}, {"winget_version", "1.9"}, {"sources", json::array()}};
    });
    agent.on("pkg_list", [](const json&) {
        return json{{"packages", json::array({{{"id", "voidtools.Everything"},
                                               {"name", "Everything"},
                                               {"installed", "1.4.1.1026"},
                                               {"available", "1.4.1.1032"},
                                               {"source", "winget"},
                                               {"pinned", nullptr},
                                               {"managed", true}}})}};
    });
    agent.on("pkg_search", [](const json&) { return json{{"results", json::array()}}; });
    agent.on("pkg_jobs", [](const json&) { return json{{"jobs", json::array()}}; });
    agent.on("pkg_show", [](const json& params) {
        return json{{"id", params.value("id", std::string{})}, {"name", "From Windows"}};
    });
    auto web = fixture_cdn();
    AgentRpcClient rpc;
    PackagesService service(
        rpc, QDir(dir.path()).filePath(QStringLiteral("packs-host")),
        PackagesService::HostCatalog{QDir(dir.path()).filePath(QStringLiteral("cache-host")), web});
    using Count = PackagesService::Count;

    auto categories = await<QVector<Count>>([&](auto done) { service.categories(done); });
    check(categories && categories->ok() && categories->value.size() == 16 &&
              categories->value[0].key == QStringLiteral("browsers") &&
              categories->value[0].count > 0,
          "Windows off, the categories come from winget's index on this computer");
    check(service.catalog_status().state == QStringLiteral("ready") &&
              service.catalog_status().packages == 49,
          "the catalog status says ready with its count");

    PackagesService::BrowseQuery query;
    query.category = QStringLiteral("Browsers");
    query.page_size = 3;
    auto page = await<PackagesService::BrowsePage>([&](auto done) { service.browse(query, done); });
    check(page && page->ok() && page->value.rows.size() == 3 && page->value.total > 3 &&
              page->value.pages == (page->value.total + 2) / 3 &&
              page->value.title == QStringLiteral("Browsers"),
          "browse pages a category");
    bool sorted = page && std::is_sorted(page->value.rows.begin(), page->value.rows.end(),
                                         [](const auto& a, const auto& b) {
                                             return a.name.compare(b.name, Qt::CaseInsensitive) < 0;
                                         });
    check(sorted, "by name");
    query.page = 99;
    page = await<PackagesService::BrowsePage>([&](auto done) { service.browse(query, done); });
    check(page && page->ok() && page->value.page == page->value.pages,
          "a page past the end is the last");
    query = {};
    query.publisher = QStringLiteral("MOZILLA");
    page = await<PackagesService::BrowsePage>([&](auto done) { service.browse(query, done); });
    check(page && page->ok() && page->value.total == 3 &&
              page->value.title == QStringLiteral("Mozilla"),
          "browse a publisher in any case, its variants folded");
    query.variants = true;
    page = await<PackagesService::BrowsePage>([&](auto done) { service.browse(query, done); });
    check(page && page->ok() && page->value.total == 6, "variants when asked");
    query = {};
    query.letter = QStringLiteral("#");
    page = await<PackagesService::BrowsePage>([&](auto done) { service.browse(query, done); });
    check(page && page->ok() && page->value.rows.front().id == QStringLiteral("7zip.7zip"),
          "browse by first letter");
    query = {};
    query.category = QStringLiteral("Cooking");
    page = await<PackagesService::BrowsePage>([&](auto done) { service.browse(query, done); });
    check(page && page->failure == PackagesService::Failure::Invalid &&
              page->error.contains(QStringLiteral("browsers")),
          "an unknown category is refused, naming the real ones");
    query = {};
    query.letter = QStringLiteral("ab");
    page = await<PackagesService::BrowsePage>([&](auto done) { service.browse(query, done); });
    check(page && page->failure == PackagesService::Failure::Invalid, "a bad letter is refused");
    query = {};
    query.sort = PackagesService::Sort::Released;
    page = await<PackagesService::BrowsePage>([&](auto done) { service.browse(query, done); });
    check(page && page->ok(), "sorting a list of 49 by release date works");
    check(page && page->ok() &&
              page->value.rows.front().id == QStringLiteral("voidtools.Everything") &&
              page->value.rows.front().release_date.size() == 10,
          "the one with a manifest and its date comes first, the rest after");
    query = {};
    query.category = QStringLiteral("browsers");
    query.query = QStringLiteral("firefox");
    page = await<PackagesService::BrowsePage>([&](auto done) { service.browse(query, done); });
    check(page && page->ok() && page->value.rows.front().id == QStringLiteral("Mozilla.Firefox"),
          "a search within a category, best first");

    auto publishers = await<QVector<Count>>([&](auto done) { service.publishers({}, 3, done); });
    check(publishers && publishers->ok() && publishers->value.size() == 3 &&
              publishers->value[0].name == QStringLiteral("Microsoft"),
          "publishers, most first, as many as asked");
    auto tags = await<QVector<Count>>(
        [&](auto done) { service.tags(QStringLiteral("browsers"), 5, done); });
    check(tags && tags->ok() && !tags->value.isEmpty() && tags->value.size() <= 5,
          "a category's tags");
    tags = await<QVector<Count>>(
        [&](auto done) { service.tags(QStringLiteral("browsers"), 0, done); });
    check(tags && tags->ok() &&
              std::all_of(tags->value.begin(), tags->value.end(),
                          [](const Count& t) { return PackagesService::readable_tag(t.name); }),
          "the tags listed are in the UI's script");
    auto all_tags = await<QVector<Count>>(
        [&](auto done) { service.tags(QStringLiteral("browsers"), 0, true, done); });
    check(all_tags && all_tags->ok() && tags && all_tags->value.size() > tags->value.size() &&
              std::any_of(all_tags->value.begin(), all_tags->value.end(),
                          [](const Count& t) { return t.name == QStringLiteral("浏览器"); }),
          "every script when asked");
    query = {};
    query.category = QStringLiteral("browsers");
    query.tag = QStringLiteral("浏览器");
    page = await<PackagesService::BrowsePage>([&](auto done) { service.browse(query, done); });
    check(page && page->ok() && page->value.total > 0, "a hidden tag still browses");

    check(PackagesService::build_label(QStringLiteral("de")) == QStringLiteral("German") &&
              PackagesService::build_label(QStringLiteral("pt-BR")) ==
                  QStringLiteral("Portuguese (Brazil)") &&
              PackagesService::build_label(QStringLiteral("MSIX")) ==
                  QStringLiteral("MSIX package") &&
              PackagesService::build_label(QStringLiteral("64-bit")) == QStringLiteral("64-bit") &&
              PackagesService::build_label(QStringLiteral("ca-valencia")).startsWith("Catalan"),
          "builds read as people say them");
    const auto dev_row = service.browse_row(QStringLiteral("Mozilla.Firefox.DeveloperEdition"));
    check(dev_row && dev_row->name == QStringLiteral("Firefox Developer Edition") &&
              dev_row->build == QStringLiteral("en-US") && dev_row->builds == 3 &&
              dev_row->to_json().at("builds") == 3,
          "a Browse row names the package without its build and counts the others");
    auto dev = await<pkg::Details>([&](auto done) {
        service.show(QStringLiteral("Mozilla.Firefox.DeveloperEdition"), {}, false, done);
    });
    check(dev && dev->ok() && dev->value.name == QStringLiteral("Firefox Developer Edition") &&
              dev->value.build == QStringLiteral("en-US") && dev->value.builds.size() == 4 &&
              dev->value.builds[3].id == QStringLiteral("Mozilla.Firefox.DeveloperEdition.de"),
          "details list the package's builds");
    if (dev && dev->ok()) {
        const auto back = pkg::Details::from_json(dev->value.to_json());
        check(back.builds.size() == 4 && back.build == QStringLiteral("en-US") &&
                  back.builds[2].build == QStringLiteral("af"),
              "and carry them through JSON");
    }
    PackagesService::SearchQuery firefoxes;
    firefoxes.query = QStringLiteral("firefox");
    auto hits =
        await<QVector<pkg::SearchHit>>([&](auto done) { service.search(firefoxes, done); });
    check(hits && hits->ok() &&
              std::none_of(hits->value.begin(), hits->value.end(),
                           [](const pkg::SearchHit& h) {
                               return h.id.startsWith(
                                          QStringLiteral("Mozilla.Firefox.DeveloperEdition.")) ||
                                      h.name.endsWith(QStringLiteral("(en-US)"));
                           }),
          "search all of winget shows each package once, without its build in its name");

    PackagesService::FindQuery find;
    find.query = QStringLiteral("everything");
    find.live = true;
    auto found =
        await<QVector<PackagesService::Found>>([&](auto done) { service.find(find, done); });
    const bool has = found && found->ok() &&
                     std::any_of(found->value.begin(), found->value.end(), [](const auto& f) {
                         return f.id == QStringLiteral("voidtools.Everything") &&
                                f.publisher == QStringLiteral("voidtools") &&
                                f.version == QStringLiteral("1.4.1.1032");
                     });
    check(has && agent.count("pkg_search") == 0,
          "Search all of winget answers from the index with Windows off");

    auto details = await<pkg::Details>(
        [&](auto done) { service.show(QStringLiteral("voidtools.everything"), {}, true, done); });
    check(details && details->ok() && details->value.origin == QStringLiteral("index") &&
              details->value.publisher == QStringLiteral("voidtools") &&
              details->value.versions.size() > 1 && !details->value.installed &&
              agent.count("pkg_show") == 0,
          "show reads the manifest with Windows off, with every version");
    details = await<pkg::Details>(
        [&](auto done) { service.show(QStringLiteral("Not.InTheIndex"), {}, false, done); });
    check(details && details->failure == PackagesService::Failure::Offline,
          "an id the index lacks needs Windows");

    auto logo = await<QByteArray>(
        [&](auto done) { service.logo(QStringLiteral("voidtools.Everything"), {}, done); });
    check(logo && logo->ok() && logo->value == tiny_png(), "a logo from the site in the manifest");
    service.set_third_party_logos(false);
    web->clear_asked();
    logo = await<QByteArray>(
        [&](auto done) { service.logo(QStringLiteral("voidtools.Everything"), {}, done); });
    check(logo && logo->ok() && logo->value.isEmpty() && web->count(QStringLiteral("google")) == 0,
          "with third-party logos off, none, and Google is not asked");
    service.set_third_party_logos(true);
    logo = await<QByteArray>([&](auto done) {
        service.logo(QStringLiteral("9NKSQGP7F2NH"), QStringLiteral("msstore"), done);
    });
    check(logo && logo->ok() && logo->value.isEmpty(), "a Store app has no logo yet");
    {
        // A later session knows where Everything's logo comes from: it asks for the logo at
        // once, without its versions or manifest (here gone, and the CDN not answering them).
        auto later_web = fixture_cdn();
        later_web->forget(QStringLiteral("https://cdn.winget.microsoft.com/cache/packages/"
                                         "voidtools.Everything/c8383de5/versionData.mszyml"));
        const QString later_cache = QDir(dir.path()).filePath(QStringLiteral("cache-host"));
        QDir(QDir(later_cache).filePath(QStringLiteral("winget/v1/packages"))).removeRecursively();
        QDir logos_dir(QDir(later_cache).filePath(QStringLiteral("logos/v1")));
        for (const QString& f : logos_dir.entryList({QStringLiteral("*.img")}, QDir::Files)) {
            logos_dir.remove(f);
        }
        // The first session writes sources.json a second after it learns a source.
        check(wait_for(
                  [&] { return QFile::exists(logos_dir.filePath(QStringLiteral("sources.json"))); },
                  3000),
              "where each logo comes from is kept on disk");
        PackagesService later(rpc, QDir(dir.path()).filePath(QStringLiteral("packs-later")),
                              PackagesService::HostCatalog{later_cache, later_web});
        auto again = await<QByteArray>(
            [&](auto done) { later.logo(QStringLiteral("voidtools.Everything"), {}, done); });
        check(again && again->ok() && again->value == tiny_png() &&
                  later_web->count(QStringLiteral("versionData")) == 1 &&
                  later_web->count(QStringLiteral("google")) == 1,
              "a later session asks for a known logo without waiting for the manifest");
    }

    rpc.set_target(1, agent.port());
    service.set_online(true);
    wait_for([&] { return service.installed_loaded(); });
    details = await<pkg::Details>(
        [&](auto done) { service.show(QStringLiteral("voidtools.Everything"), {}, false, done); });
    check(details && details->ok() && details->value.installed &&
              details->value.installed->version == QStringLiteral("1.4.1.1026") &&
              agent.count("pkg_show") == 0,
          "with Windows on, the index's details carry what Windows has installed");
    details = await<pkg::Details>(
        [&](auto done) { service.show(QStringLiteral("Not.InTheIndex"), {}, false, done); });
    check(details && details->ok() && details->value.name == QStringLiteral("From Windows") &&
              details->value.origin == QStringLiteral("windows"),
          "an id the index lacks is asked of Windows");
    PackagesService::SearchQuery store;
    store.query = QStringLiteral("whatsapp");
    store.source = QStringLiteral("msstore");
    (void)await<QVector<pkg::SearchHit>>([&](auto done) { service.search(store, done); });
    check(agent.count("pkg_search") == 1, "the Microsoft Store is searched in Windows");
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    catalog_tests();
    pack_tests();
    request_tests();
    item_tests();
    QTemporaryDir dir;
    service_tests(dir);
    old_agent_tests(dir);
    host_catalog_tests(dir);
    std::printf("%s\n", g_failures == 0 ? "PASS" : "FAILED");
    return g_failures == 0 ? 0 : 1;
}
