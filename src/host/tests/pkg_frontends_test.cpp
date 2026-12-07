#include "fake_agent.hpp"
#include "fake_fetcher.hpp"
#include "fake_qmp.hpp"
#include "lsw/host/app/cli_parser.hpp"
#include "lsw/host/cli/command_line.hpp"
#include "lsw/host/cli/guest_access.hpp"
#include "lsw/host/cli/pkg_area.hpp"
#include "lsw/host/link/agent_rpc_client.hpp"
#include "lsw/host/mcp/tools/package_tools.hpp"
#include "lsw/host/services/packages_service.hpp"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QThread>
#include <cstdio>
#include <functional>
#include <thread>

using lsw::host::cli::CommandLine;
using lsw::host::cli::ExitCode;
using lsw::host::cli::GuestAccess;
using lsw::host::cli::Output;
using lsw::host::link::AgentRpcClient;
using lsw::host::services::PackagesService;
using nlohmann::json;

namespace {

int g_failures = 0;

// What the CLI fetches winget's catalog through: offline unless a test gives it answers.
std::shared_ptr<FakeFetcher> g_web = std::make_shared<FakeFetcher>();

void check(bool ok, const std::string& label) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", label.c_str());
    if (!ok) {
        ++g_failures;
    }
}

void pump(int ms) {
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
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

json job_json(const std::string& id) {
    return {{"job", id},
            {"origin", "cli"},
            {"started_at", "2026-12-01T14:02:00Z"},
            {"finished_at", "2026-12-01T14:05:00Z"},
            {"items", json::array({{{"id", "Spotify.Spotify"},
                                    {"name", "Spotify"},
                                    {"action", "install"},
                                    {"state", "failed"},
                                    {"message", "The installer refuses to run elevated"}},
                                   {{"id", "Logitech.GHUB"},
                                    {"name", "Logitech G HUB"},
                                    {"action", "install"},
                                    {"state", "done"},
                                    {"version", "2024.9"},
                                    {"started_at", "2026-12-01T14:02:00Z"},
                                    {"finished_at", "2026-12-01T14:02:52Z"}},
                                   {{"id", "Microsoft.Teams"},
                                    {"name", "Microsoft Teams"},
                                    {"action", "install"},
                                    {"state", "failed"},
                                    {"reason", "in_use"}}})}};
}

void serve_packages(FakeAgent& agent) {
    agent.on("system_info", [](const json&) { return json{{"agent_version", "0.4.0"}}; });
    agent.on("pkg_status", [](const json&) {
        return json{
            {"available", true},
            {"winget_version", "1.9.25200"},
            {"sources", json::array({{{"name", "winget"}, {"refreshed_at", "2026-11-30T10:00:00Z"}},
                                     {{"name", "msstore"}, {"refreshed_at", nullptr}}})}};
    });
    agent.on("pkg_list", [](const json&) {
        return json{{"packages", json::array({
                                     {{"id", "Adobe.CreativeCloud"},
                                      {"name", "Adobe Creative Cloud"},
                                      {"installed", "6.3"},
                                      {"available", "6.4"},
                                      {"source", "winget"},
                                      {"managed", true}},
                                     {{"id", "Microsoft.Teams"},
                                      {"name", "Microsoft Teams"},
                                      {"installed", "24335"},
                                      {"source", "winget"},
                                      {"scope", "user"},
                                      {"managed", true}},
                                     {{"id", "ARP\\Machine\\X64\\Foo"},
                                      {"name", "Foo"},
                                      {"installed", "1"},
                                      {"managed", false}},
                                 })}};
    });
    agent.on("pkg_search", [](const json&) {
        return json{{"results", json::array({{{"id", "Mozilla.Firefox"},
                                              {"name", "Firefox"},
                                              {"version", "133.0"},
                                              {"source", "winget"}}})}};
    });
    agent.on("pkg_show", [](const json& p) {
        return json{{"id", p.value("id", std::string{})},
                    {"name", "Adobe Creative Cloud"},
                    {"version", "6.4"}};
    });
    agent.on("pkg_start", [](const json&) { return json{{"job", "j9"}}; });
    agent.on("pkg_jobs", [](const json& p) {
        if (!p.contains("job")) {
            json cancelled = job_json("jc");
            cancelled["items"] = json::array(
                {{{"id", "Microsoft.VisualStudioCode"}, {"action", "install"}, {"state", "cancelled"}}});
            return json{{"jobs", json::array({job_json("j1"), cancelled})}};
        }
        return json{{"jobs", json::array({job_json(p.value("job", std::string{"j1"}))})}};
    });
    agent.on("pkg_job_log", [](const json&) {
        return json{
            {"text", "Found Spotify [Spotify.Spotify]\n"}, {"next_offset", 33}, {"done", true}};
    });
    agent.on("pkg_cancel", [](const json&) { return json::object(); });
    agent.on("pkg_pin", [](const json&) { return json::object(); });
    agent.on("pkg_bootstrap", [](const json&) { return json{{"job", "boot"}}; });
}

class FakeGuest final : public GuestAccess {
public:
    explicit FakeGuest(std::uint16_t port, bool off = false) : off_(off) {
        rpc_.set_target(1, port);
    }

    AgentRpcClient& rpc() override { return rpc_; }

    lsw::host::services::automation::QmpChannel& qmp() override { return qmp_; }

    ExitCode ensure(bool may_start, Output&, QString* why) override {
        ++ensures;
        last_may_start = may_start;
        if (off_) {
            *why = QStringLiteral("Windows is off");
            return ExitCode::Offline;
        }
        return ExitCode::Done;
    }

    int ensures = 0;
    bool last_may_start = false;

private:
    AgentRpcClient rpc_;
    FakeQmp qmp_;
    bool off_;
};

struct Ran {
    ExitCode code;
    QString out;
    QString err;
};

QString read_back(std::FILE* file) {
    std::fflush(file);
    std::rewind(file);
    QByteArray bytes;
    char buffer[4096];
    std::size_t n = 0;
    while ((n = std::fread(buffer, 1, sizeof(buffer), file)) > 0) {
        bytes.append(buffer, static_cast<qsizetype>(n));
    }
    std::fclose(file);
    return QString::fromUtf8(bytes);
}

Ran run(GuestAccess& guest, const QString& config, QStringList words) {
    words.prepend(QStringLiteral("pkg"));
    words.prepend(QStringLiteral("/whatever/lsw"));
    std::FILE* out = std::tmpfile();
    std::FILE* err = std::tmpfile();
    auto line = CommandLine::standard();
    const ExitCode code = line.run(words, {guest, out, err, config, QStringLiteral("lsw"),
                                           QDir(config).filePath(QStringLiteral("cache")), g_web});
    return {code, read_back(out), read_back(err)};
}

void parse_tests() {
    const auto line = CommandLine::standard();
    const QStringList commands = {
        "status",
        "bootstrap",
        "search adobe",
        "search --category hardware --json",
        "search fire --all --source winget --exact --count 5",
        "show Adobe.CreativeCloud --versions",
        "install Microsoft.Office Logitech.GHUB@2024.9 --scope machine --interactive --detach",
        "list --upgradable",
        "list --pinned",
        "list --all",
        "upgrade --all",
        "upgrade A.B --scope user",
        "uninstall Apple.iTunes --yes",
        "pin Corsair.iCUE.5 --version 5.19",
        "unpin Corsair.iCUE.5",
        "jobs",
        "jobs j1 --follow",
        "log j1 0 --follow",
        "cancel j1",
        "cancel j1 2",
        "retry j1 --scope user",
        "retry j1 0 1 --detach",
        "sources --refresh",
        "pack list",
        "pack show Creative",
        "pack apply Creative --scope machine --detach",
        "pack export Work out.json",
        "pack export --installed Work --description d",
        "pack import exported.json --name Desk",
        "pack new Desk --description d A.B C.D@1",
        "pack add Desk E.F",
        "pack remove Desk A.B",
        "pack rename Desk Desk2",
        "pack delete Desk2",
        "--no-start --json status",
    };
    for (const auto& command : commands) {
        QStringList argv = {QStringLiteral("lsw-manager"), QStringLiteral("pkg")};
        argv += command.split(QLatin1Char(' '));
        const auto parsed = line.parse(argv);
        check(parsed.invocation.has_value(), ("parses: pkg " + command).toStdString());
    }
    const auto global = line.parse({"x", "pkg", "--no-start", "--json", "status"});
    check(global.invocation && global.invocation->no_start && global.invocation->json,
          "global options go before the command too");
    const auto pack = line.parse({"x", "pkg", "pack", "export", "--installed", "Work"});
    check(pack.invocation && pack.invocation->command == "pack export" &&
              pack.invocation->flag("installed") && pack.invocation->args == QStringList{"Work"},
          "two-word commands take their own options");
    check(!line.parse({"x", "pkg", "install"}).invocation, "install needs an id");
    check(!line.parse({"x", "pkg", "install", "A", "--bogus"}).invocation, "unknown options fail");
    check(!line.parse({"x", "pkg", "pin", "A", "--version"}).invocation, "a value is needed");
    check(!line.parse({"x", "pkg", "frob"}).invocation, "unknown commands fail");
    check(!line.parse({"x", "pkg", "install", "--help"}).help.isEmpty(), "install --help");
    check(!line.parse({"x", "pkg"}).help.isEmpty() &&
              !line.parse({"x", "pkg", "help"}).help.isEmpty(),
          "the area alone prints its help");
    check(line.handles({"/usr/bin/lsw", "pkg"}) && line.handles({"lsw-manager", "pkg", "list"}) &&
              line.handles({"anything", "pkg"}),
          "argv[0] does not matter");
}

void old_forms_tests() {
    using lsw::host::app::CliParser;
    const auto line = CommandLine::standard();
    const QStringList install = {"lsw-manager", "-L",       "--iso",   "/tmp/win.iso", "-e",
                                 "Windows 11",  "-l",       "English", "-u",           "bob",
                                 "-p",          "pw",       "-N",      "pc",           "--cpu",
                                 "4",           "--memory", "8192",    "--disk",       "60"};
    check(!line.handles(install), "the install flags are not an area");
    const auto o = CliParser::parse(install);
    check(o.accept_license && o.iso_path == "/tmp/win.iso" && o.edition_label == "Windows 11" &&
              o.language_label == "English" && o.user_name == "bob" && o.user_password == "pw" &&
              o.computer_name == "pc" && o.cpu_cores == 4 && o.memory_mib == 8192 &&
              o.disk_gib == 60 && o.unattended(),
          "the install flags parse as before");
    const QStringList launch = {"lsw-manager", "--launch", "notepad"};
    check(!line.handles(launch) && CliParser::parse(launch).launch_app_id == "notepad",
          "--launch parses as before");
    const QStringList reinstall = {"lsw-manager", "--reinstall"};
    check(!line.handles(reinstall) && CliParser::parse(reinstall).reinstall,
          "--reinstall parses as before");
    QTemporaryDir dir;
    const QString file = QDir(dir.path()).filePath(QStringLiteral("doc.txt"));
    QFile(file).open(QIODevice::WriteOnly);
    const QStringList open = {"lsw-manager", file, "--launch", "word"};
    const auto opened = CliParser::parse(open);
    check(!line.handles(open) && opened.files == QStringList{file} &&
              opened.launch_app_id == "word",
          "files to open parse as before");
    check(!line.handles({"lsw-manager", "--version"}) && !line.handles({"lsw-manager"}),
          "--version and no argument stay with the manager");
}

void cli_tests() {
    QTemporaryDir config;
    FakeAgent agent;
    serve_packages(agent);
    FakeGuest guest(agent.port());

    auto r = run(guest, config.path(), {"search", "adobe"});
    check(r.code == ExitCode::Done && r.out.contains("Adobe.CreativeCloud") && guest.ensures == 0 &&
              agent.requests().empty(),
          "search reads the catalog without Windows");
    r = run(guest, config.path(), {"search", "zzzz"});
    check(r.code == ExitCode::NoMatch, "nothing matched is exit 3");
    r = run(guest, config.path(), {"search", "--category", "nonsense"});
    check(r.code == ExitCode::Usage, "an unknown category is exit 2");
    r = run(guest, config.path(), {"search", "fire", "--all", "--json"});
    const auto found = json::parse(r.out.toStdString(), nullptr, false);
    check(r.code == ExitCode::Done && found.is_array() && found.size() == 1 &&
              found[0]["from"] == "winget" && last(agent, "pkg_search")["query"] == "fire",
          "search --all asks winget and prints one JSON array");
    check(guest.last_may_start, "commands may start Windows by default");

    r = run(guest, config.path(), {"status"});
    check(r.code == ExitCode::Done && r.out.contains("1.9.25200"), "status");
    r = run(guest, config.path(), {"sources", "--refresh"});
    check(r.code == ExitCode::Done && last(agent, "pkg_status").value("refresh", false),
          "sources --refresh");
    check(!r.out.contains(QStringLiteral("never never")) &&
              r.out.contains(QStringLiteral("asked live")),
          "sources says the Store is asked live, not never never");
    r = run(guest, config.path(), {"show", "Adobe.CreativeCloud", "--versions"});
    check(r.code == ExitCode::Done && last(agent, "pkg_show")["versions"] == true,
          "show --versions");
    r = run(guest, config.path(), {"list", "--upgradable"});
    check(r.code == ExitCode::Done && r.out.contains("Adobe.CreativeCloud") &&
              !r.out.contains("Microsoft.Teams"),
          "list --upgradable");
    r = run(guest, config.path(), {"list", "--all", "--json"});
    check(json::parse(r.out.toStdString(), nullptr, false).size() == 3, "list --all --json");

    r = run(guest, config.path(),
            {"install", "Adobe.CreativeCloud", "Logitech.GHUB@2024.9", "--scope", "machine",
             "--detach"});
    json start = last(agent, "pkg_start");
    check(r.code == ExitCode::Done && start["origin"] == "cli" && start["scope"] == "machine" &&
              start["ops"][0]["action"] == "upgrade" && start["ops"][1]["version"] == "2024.9",
          "install --detach starts the job through the service");
    r = run(guest, config.path(), {"install", "Logitech.GHUB"});
    check(r.code == ExitCode::Failed && r.out.contains("Spotify.Spotify"),
          "install follows the job, and a failed package is exit 1");
    check(r.out.contains("Installed 2024.9 in 52 s") &&
              r.out.contains("Close Microsoft Teams in Windows and retry."),
          "its summary has the durations and the reasons' hints");
    r = run(guest, config.path(), {"jobs", "j1", "--json"});
    const auto job_doc = json::parse(r.out.toStdString(), nullptr, false);
    check(job_doc.is_object() && job_doc["items"][1]["seconds"] == 52 &&
              job_doc["items"][2]["reason"] == "in_use" && job_doc["items"][2]["hint"].is_string(),
          "jobs --json carries seconds, reason and hint");
    r = run(guest, config.path(), {"upgrade", "--all", "--detach"});
    check(r.code == ExitCode::Done && last(agent, "pkg_start")["ops"][0]["id"] == "*",
          "upgrade --all");
    r = run(guest, config.path(), {"uninstall", "Microsoft.Teams", "--yes", "--detach"});
    check(r.code == ExitCode::Done && last(agent, "pkg_start")["ops"][0]["action"] == "uninstall",
          "uninstall");
    check(last(agent, "pkg_start")["ops"][0].value("scope", "") == "user" &&
              !last(agent, "pkg_start").contains("scope"),
          "an uninstall passes the scope Windows listed it in, the job keeps the default");
    r = run(guest, config.path(), {"uninstall", "Apple.iTunes", "--yes"});
    check(r.code == ExitCode::NoMatch && r.err.contains("not installed"),
          "uninstalling what is not installed is exit 3");
    r = run(guest, config.path(), {"install", "A.B", "--scope", "everyone"});
    check(r.code == ExitCode::Usage, "a bad scope is exit 2");
    r = run(guest, config.path(), {"pin", "Corsair.iCUE.5", "--version", "5.19"});
    check(r.code == ExitCode::Done && last(agent, "pkg_pin")["version"] == "5.19", "pin --version");
    r = run(guest, config.path(), {"unpin", "Corsair.iCUE.5"});
    check(r.code == ExitCode::Done && last(agent, "pkg_pin")["remove"] == true, "unpin");
    r = run(guest, config.path(), {"jobs"});
    check(r.code == ExitCode::Done && r.out.contains("j1"), "jobs");
    const auto cancelled_row = r.out.split(QLatin1Char('\n')).filter(QStringLiteral("jc\t"));
    check(cancelled_row.size() == 1 && cancelled_row.first().contains(QStringLiteral("\tcli\tcancelled\t")),
          "a cancelled job is listed as cancelled, not done");
    r = run(guest, config.path(), {"jobs", "j1"});
    check(r.code == ExitCode::Done && last(agent, "pkg_jobs")["job"] == "j1", "jobs <job>");
    r = run(guest, config.path(), {"log", "j1", "0"});
    check(r.code == ExitCode::Done && r.out.contains("Found Spotify") &&
              last(agent, "pkg_job_log")["item"] == 0,
          "log");
    r = run(guest, config.path(), {"cancel", "j1", "1"});
    check(r.code == ExitCode::Done && last(agent, "pkg_cancel")["item"] == 1, "cancel <item>");
    r = run(guest, config.path(), {"retry", "j1", "--scope", "user", "--detach"});
    start = last(agent, "pkg_start");
    check(r.code == ExitCode::Done && start["scope"] == "user" && start["ops"].size() == 2,
          "retry --scope user");
    r = run(guest, config.path(), {"bootstrap", "--detach"});
    check(r.code == ExitCode::Done && agent.count("pkg_bootstrap") == 1, "bootstrap");

    r = run(guest, config.path(), {"pack", "new", "Desk", "--description", "d", "Logitech.GHUB"});
    check(r.code == ExitCode::Done, "pack new");
    r = run(guest, config.path(),
            {"pack", "add", "Desk", "Elgato.StreamDeck@6.8", "Microsoft.Teams"});
    check(r.code == ExitCode::Done && r.out.contains("3 packages"), "pack add");
    r = run(guest, config.path(), {"pack", "remove", "Desk", "Logitech.GHUB"});
    check(r.code == ExitCode::Done && r.out.contains("2 packages"), "pack remove");
    const QString exported = QDir(config.path()).filePath(QStringLiteral("desk-out.json"));
    r = run(guest, config.path(), {"pack", "export", "Desk", exported});
    check(r.code == ExitCode::Done && QFile::exists(exported), "pack export <file>");
    r = run(guest, config.path(), {"pack", "import", exported, "--name", "Imported"});
    check(r.code == ExitCode::Done, "pack import");
    r = run(guest, config.path(), {"pack", "rename", "Imported", "Spare"});
    check(r.code == ExitCode::Done, "pack rename");
    r = run(guest, config.path(), {"pack", "delete", "Spare", "--yes"});
    check(r.code == ExitCode::Done, "pack delete");
    r = run(guest, config.path(), {"pack", "show", "Desk"});
    check(r.code == ExitCode::Done && r.out.contains("Elgato.StreamDeck"), "pack show");
    r = run(guest, config.path(), {"pack", "list", "--json"});
    check(json::parse(r.out.toStdString(), nullptr, false).size() == 1,
          "pack list lists your packs and no built-in ones");
    const int starts = agent.count("pkg_start");
    r = run(guest, config.path(), {"pack", "apply", "Desk", "--detach"});
    check(r.code == ExitCode::Done && agent.count("pkg_start") == starts + 1 &&
              last(agent, "pkg_start")["ops"].size() == 1 &&
              last(agent, "pkg_start")["ops"][0]["id"] == "Elgato.StreamDeck",
          "pack apply installs what is missing");
    r = run(guest, config.path(), {"pack", "export", "--installed", "Work"});
    check(r.code == ExitCode::Done && r.out.contains("Saved Work, 2 packages"),
          "pack export --installed");
    r = run(guest, config.path(), {"pack", "show", "Nope"});
    check(r.code == ExitCode::NoMatch, "an unknown pack is exit 3");

    FakeGuest off(agent.port(), true);
    const int before = agent.count("pkg_start");
    r = run(off, config.path(), {"install", "Logitech.GHUB", "--no-start"});
    check(r.code == ExitCode::Offline && !off.last_may_start && agent.count("pkg_start") == before,
          "--no-start with Windows off is exit 4 and starts nothing");

    FakeAgent old;
    old.on("system_info", [](const json&) { return json{{"agent_version", "0.3.3"}}; });
    FakeGuest old_guest(old.port());
    r = run(old_guest, config.path(), {"status"});
    check(r.code == ExitCode::Offline && r.err.contains("too old for Packages"),
          "an old agent is exit 4 with one clear message");
    r = run(old_guest, config.path(), {"install", "Logitech.GHUB", "--detach"});
    check(r.code == ExitCode::Offline && r.err.contains("too old for Packages"),
          "every command says the same");
}

json call_tool(lsw::host::mcp::PackageTool& tool, const json& args) {
    json result;
    bool done = false;
    std::thread caller([&] {
        result = tool.call(args);
        done = true;
    });
    QElapsedTimer timer;
    timer.start();
    while (!done && timer.elapsed() < 10000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
    caller.join();
    return result;
}

void mcp_tests() {
    QTemporaryDir config;
    FakeAgent agent;
    serve_packages(agent);
    AgentRpcClient rpc;
    rpc.set_target(1, agent.port());
    PackagesService service(
        rpc, QDir(config.path()).filePath(QStringLiteral("packs")),
        PackagesService::HostCatalog{QDir(config.path()).filePath(QStringLiteral("cache-packs")),
                                     std::make_shared<FakeFetcher>()});
    service.set_online(true, false);
    auto tools = lsw::host::mcp::PackageTool::all(service);
    const auto tool = [&](const std::string& name) -> lsw::host::mcp::PackageTool& {
        for (auto& t : tools) {
            if (t->name() == name) {
                return *t;
            }
        }
        std::abort();
    };
    const auto ok = [](const json& result) { return result.value("isError", true) == false; };
    const auto body = [](const json& result) {
        return json::parse(result["content"][0]["text"].get<std::string>(), nullptr, false);
    };

    auto r = call_tool(tool("pkg_status"), {{"refresh", true}});
    check(ok(r) && last(agent, "pkg_status").value("refresh", false), "pkg_status refresh");
    r = call_tool(tool("pkg_search"), {{"query", "adobe"}});
    check(ok(r) && body(r).size() == 2 && agent.count("pkg_search") == 0, "pkg_search catalog");
    r = call_tool(tool("pkg_search"), {{"query", "fire"}, {"all", true}});
    check(ok(r) && agent.count("pkg_search") == 1, "pkg_search all");
    r = call_tool(tool("pkg_show"), {{"id", "Adobe.CreativeCloud"}, {"versions", true}});
    check(ok(r) && last(agent, "pkg_show")["versions"] == true, "pkg_show");
    r = call_tool(tool("pkg_list"), {{"shown", "updates"}});
    check(ok(r) && body(r).size() == 1, "pkg_list updates");
    r = call_tool(tool("pkg_install"), {{"ids", {"Logitech.GHUB"}}, {"scope", "machine"}});
    check(ok(r) && body(r)["job"] == "j9" && last(agent, "pkg_start")["scope"] == "machine",
          "pkg_install");
    r = call_tool(tool("pkg_upgrade"), {{"all", true}});
    check(ok(r) && last(agent, "pkg_start")["ops"][0]["id"] == "*", "pkg_upgrade all");
    r = call_tool(tool("pkg_uninstall"), {{"ids", {"Microsoft.Teams"}}});
    check(ok(r) && last(agent, "pkg_start")["ops"][0]["action"] == "uninstall", "pkg_uninstall");
    r = call_tool(tool("pkg_uninstall"), {{"ids", {"Apple.iTunes"}}});
    check(!ok(r) && body(r)["failure"] == "no_match", "pkg_uninstall of nothing installed");
    r = call_tool(tool("pkg_pin"), {{"id", "Corsair.iCUE.5"}, {"remove", true}});
    check(ok(r) && last(agent, "pkg_pin")["remove"] == true, "pkg_pin remove");
    r = call_tool(tool("pkg_jobs"), json::object());
    check(ok(r) && !body(r).empty() && last(agent, "pkg_jobs").empty(), "pkg_jobs");
    r = call_tool(tool("pkg_job_log"), {{"job", "j1"}, {"item", 0}});
    check(ok(r) && body(r)["next_offset"] == 33, "pkg_job_log");
    r = call_tool(tool("pkg_cancel"), {{"job", "j1"}, {"item", 1}});
    check(ok(r) && last(agent, "pkg_cancel")["item"] == 1, "pkg_cancel");
    r = call_tool(tool("pkg_jobs"), {{"job", "j1"}});
    check(ok(r) && body(r)["items"][2]["hint"] == "Close Microsoft Teams in Windows and retry.",
          "pkg_jobs gives the same hint");
    r = call_tool(tool("pkg_retry"), {{"job", "j1"}, {"scope", "user"}});
    check(ok(r) && last(agent, "pkg_start")["scope"] == "user", "pkg_retry");
    r = call_tool(tool("pkg_bootstrap"), json::object());
    check(ok(r) && body(r)["job"] == "boot", "pkg_bootstrap");
    check(service
              .create_pack({QStringLiteral("Mine"),
                            {},
                            {{QStringLiteral("A.One"), {}, {}},
                             {QStringLiteral("B.Two"), {}, {}},
                             {QStringLiteral("C.Three"), {}, {}},
                             {QStringLiteral("D.Four"), {}, {}}}})
              .ok(),
          "a pack for the tools");
    r = call_tool(tool("pkg_packs"), json::object());
    check(ok(r) && body(r).size() == service.packs().all().size() &&
              body(r).dump().find("\"Mine\"") != std::string::npos &&
              body(r).dump().find("starter") == std::string::npos,
          "pkg_packs lists your packs");
    r = call_tool(tool("pkg_pack_apply"), {{"name", "Mine"}});
    check(ok(r) && last(agent, "pkg_start")["ops"].size() == 4,
          "pkg_pack_apply installs the four missing");

    FakeAgent old;
    AgentRpcClient old_rpc;
    old_rpc.set_target(1, old.port());
    PackagesService old_service(
        old_rpc, QDir(config.path()).filePath(QStringLiteral("p2")),
        PackagesService::HostCatalog{QDir(config.path()).filePath(QStringLiteral("cache-p2")),
                                     std::make_shared<FakeFetcher>()});
    old_service.set_online(true, false);
    auto old_tools = lsw::host::mcp::PackageTool::all(old_service);
    r = call_tool(*old_tools.front(), json::object());
    check(!ok(r) && body(r)["failure"] == "agent_too_old", "an old agent is agent_too_old");
}

}  // namespace

QString fixture(const QString& name) {
    return QDir(QStringLiteral(LSW_WINGET_FIXTURES)).filePath(name);
}

QByteArray tiny_png() {
    return QByteArray::fromBase64("iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQ"
                                  "DwAEhQGAhKmMIQAAAABJRU5ErkJggg==");
}

std::shared_ptr<FakeFetcher> fixture_cdn() {
    auto web = std::make_shared<FakeFetcher>();
    const QString cdn = QStringLiteral("https://cdn.winget.microsoft.com/cache/");
    web->answer_file(cdn + QStringLiteral("source2.msix"), fixture(QStringLiteral("source2.msix")));
    web->answer_file(
        cdn + QStringLiteral("packages/voidtools.Everything/c8383de5/versionData.mszyml"),
        fixture(QStringLiteral("voidtools.Everything.versionData.mszyml")));
    web->answer_file(cdn + QStringLiteral("manifests/v/voidtools/Everything/1.4.1.1032/16cd"),
                     fixture(QStringLiteral("voidtools.Everything.manifest.yaml")));
    lsw::host::services::winget::WebFetcher::Response icon;
    icon.status = 200;
    icon.body = tiny_png();
    web->answer(
        lsw::host::services::winget::PackageLogos::favicon_url(QStringLiteral("voidtools.com")),
        icon);
    web->answer_file(
        cdn + QStringLiteral(
                  "packages/Mozilla.Firefox.DeveloperEdition/a5e25d3f/versionData.mszyml"),
        fixture(QStringLiteral("Mozilla.Firefox.DeveloperEdition.versionData.mszyml")));
    web->answer_file(cdn + QStringLiteral("manifests/m/Mozilla/Firefox/DeveloperEdition/162.0/3590"),
                     fixture(QStringLiteral("Mozilla.Firefox.DeveloperEdition.manifest.yaml")));
    return web;
}

// Browse, the categories, publishers, tags, logos and show from winget's index on this computer,
// through lsw pkg and the MCP tools, with Windows off.
void catalog_frontend_tests() {
    FakeAgent agent;
    QTemporaryDir config;
    FakeGuest off(agent.port(), true);
    const auto before = g_web;
    g_web = fixture_cdn();

    auto r = run(off, config.path(), {"categories", "--no-start"});
    check(r.code == ExitCode::Done && r.out.contains("browsers\tBrowsers\t") &&
              r.out.split('\n', Qt::SkipEmptyParts).size() == 16 && off.ensures == 0,
          "pkg categories lists the sixteen with Windows off, never asking for it");
    r = run(off, config.path(), {"browse", "browsers", "--count", "2", "--json"});
    auto doc = json::parse(r.out.toStdString(), nullptr, false);
    check(r.code == ExitCode::Done && doc["packages"].size() == 2 && doc["page"] == 1 &&
              doc["total"].get<int>() > 2 && doc["title"] == "Browsers",
          "pkg browse <category> --count --json pages");
    r = run(off, config.path(), {"browse", "--publisher", "mozilla"});
    check(r.code == ExitCode::Done && r.out.contains("Mozilla.Firefox\t") &&
              !r.out.contains("DeveloperEdition.af"),
          "pkg browse --publisher folds language builds");
    r = run(off, config.path(), {"browse", "--sort", "popular"});
    check(r.code == ExitCode::Usage, "there is no popularity to sort by");
    r = run(off, config.path(), {"browse", "cooking"});
    check(r.code == ExitCode::Usage && r.err.contains("browsers"),
          "an unknown category is bad usage");
    r = run(off, config.path(), {"browse", "--publisher", "Nobody"});
    check(r.code == ExitCode::NoMatch, "an unknown publisher matches nothing");
    r = run(off, config.path(), {"publishers", "--count", "2"});
    check(r.code == ExitCode::Done && r.out.startsWith("Microsoft\t") &&
              r.out.split('\n', Qt::SkipEmptyParts).size() == 2,
          "pkg publishers");
    r = run(off, config.path(), {"tags", "browsers", "--count", "3"});
    check(r.code == ExitCode::Done && r.out.split('\n', Qt::SkipEmptyParts).size() == 3,
          "pkg tags");
    r = run(off, config.path(), {"tags", "browsers", "--count", "100"});
    check(r.code == ExitCode::Done && !r.out.contains(QStringLiteral("浏览器")) &&
              r.out.contains("gecko\t"),
          "pkg tags leaves out tags in another script");
    r = run(off, config.path(), {"tags", "browsers", "--count", "100", "--all-scripts"});
    check(r.code == ExitCode::Done && r.out.contains(QStringLiteral("浏览器")),
          "and --all-scripts lists them");
    r = run(off, config.path(), {"browse", "browsers", "--tag", "浏览器", "--json"});
    check(r.code == ExitCode::Done &&
              json::parse(r.out.toStdString(), nullptr, false)["total"].get<int>() > 0,
          "--tag still takes one");
    r = run(off, config.path(), {"browse", "--publisher", "mozilla"});
    check(r.code == ExitCode::Done &&
              r.out.contains("Mozilla.Firefox.DeveloperEdition\tFirefox Developer Edition (+3 "
                             "builds)\t") &&
              r.out.contains("Mozilla.Firefox\tMozilla Firefox\t"),
          "pkg browse names a package without its build and counts the others");
    r = run(off, config.path(),
            {"show", "Mozilla.Firefox.DeveloperEdition", "--no-start"});
    check(r.code == ExitCode::Done &&
              r.out.contains("Build\tEnglish (United States)") &&
              r.out.contains("Mozilla.Firefox.DeveloperEdition.de"),
          "pkg show names the build and the other builds");
    r = run(off, config.path(),
            {"show", "Mozilla.Firefox.DeveloperEdition", "--no-start", "--json"});
    doc = json::parse(r.out.toStdString(), nullptr, false);
    check(r.code == ExitCode::Done && doc["builds"].size() == 4 && doc["build"] == "en-US",
          "and --json lists them");
    r = run(off, config.path(), {"search", "everything", "--all", "--no-start"});
    check(r.code == ExitCode::Done &&
              r.out.contains("voidtools.Everything\tEverything\tvoidtools") &&
              agent.count("pkg_search") == 0,
          "pkg search --all searches all of winget with Windows off");
    r = run(off, config.path(), {"show", "voidtools.Everything", "--no-start", "--json"});
    doc = json::parse(r.out.toStdString(), nullptr, false);
    check(r.code == ExitCode::Done && doc["origin"] == "index" && doc["publisher"] == "voidtools" &&
              doc["installed"].is_null() && agent.count("pkg_show") == 0,
          "pkg show reads the manifest with Windows off");
    const QString logo_file = QDir(config.path()).filePath(QStringLiteral("everything.png"));
    r = run(off, config.path(), {"logo", "voidtools.Everything", logo_file});
    QFile written(logo_file);
    check(r.code == ExitCode::Done && written.open(QIODevice::ReadOnly) &&
              written.readAll() == tiny_png(),
          "pkg logo writes the logo");
    r = run(off, config.path(), {"logo", "Not.InTheIndex"});
    check(r.code == ExitCode::NoMatch, "a package without a logo matches nothing");
    r = run(off, config.path(), {"logos", "--json"});
    check(r.code == ExitCode::Done &&
              json::parse(r.out.toStdString(), nullptr, false)["third_party_logos"] == true,
          "pkg logos says whether site icons are on");
    r = run(off, config.path(), {"logos", "maybe"});
    check(r.code == ExitCode::Usage, "logos takes on or off");
    r = run(off, config.path(), {"sources", "--no-start", "--json"});
    doc = json::parse(r.out.toStdString(), nullptr, false);
    check(r.code == ExitCode::Offline && doc["index"]["state"] == "ready" &&
              doc["index"]["packages"] == 49,
          "pkg sources shows the index even with Windows off");
    check(doc.contains("error") && !doc["error"].get<std::string>().empty(),
          "and says in it why Windows did not answer");
    r = run(off, config.path(), {"status", "--no-start", "--json"});
    doc = json::parse(r.out.toStdString(), nullptr, false);
    check(r.code == ExitCode::Offline && doc.is_object() && doc.contains("error"),
          "a command that needs Windows writes its error as the JSON document");
    r = run(off, config.path(), {"show", "Not.InTheIndex", "--no-start"});
    check(r.code == ExitCode::Offline && r.err.contains("index on this computer has no"),
          "show of an id the index lacks says only Windows could still know it");

    AgentRpcClient rpc;
    PackagesService service(
        rpc, QDir(config.path()).filePath(QStringLiteral("packs")),
        PackagesService::HostCatalog{QDir(config.path()).filePath(QStringLiteral("cache-mcp")),
                                     fixture_cdn()});
    auto tools = lsw::host::mcp::PackageTool::all(service);
    const auto tool = [&](const std::string& name) -> lsw::host::mcp::PackageTool& {
        for (auto& t : tools) {
            if (t->name() == name) {
                return *t;
            }
        }
        std::abort();
    };
    const auto ok = [](const json& result) { return result.value("isError", true) == false; };
    const auto body = [](const json& result) {
        return json::parse(result["content"][0]["text"].get<std::string>(), nullptr, false);
    };
    auto t = call_tool(tool("pkg_catalog"), json::object());
    check(ok(t) && body(t)["state"] == "ready" && body(t)["packages"] == 49, "pkg_catalog");
    t = call_tool(tool("pkg_categories"), json::object());
    check(ok(t) && body(t).size() == 16, "pkg_categories");
    t = call_tool(tool("pkg_browse"), {{"category", "browsers"}, {"count", 2}, {"page", 2}});
    check(ok(t) && body(t)["packages"].size() == 2 && body(t)["page"] == 2, "pkg_browse");
    t = call_tool(tool("pkg_browse"), {{"category", "cooking"}});
    check(!ok(t) && body(t)["failure"] == "invalid", "pkg_browse refuses an unknown category");
    t = call_tool(tool("pkg_publishers"), {{"filter", "moz"}});
    check(ok(t) && body(t).size() == 1 && body(t)[0]["name"] == "Mozilla", "pkg_publishers");
    t = call_tool(tool("pkg_tags"), {{"category", "browsers"}, {"count", 2}});
    check(ok(t) && body(t).size() == 2, "pkg_tags");
    t = call_tool(tool("pkg_tags"), {{"category", "browsers"}, {"count", 100}});
    const bool hides = ok(t) && body(t).dump().find("浏览器") == std::string::npos;
    t = call_tool(tool("pkg_tags"),
                  {{"category", "browsers"}, {"count", 100}, {"all_scripts", true}});
    check(hides && ok(t) && body(t).dump().find("浏览器") != std::string::npos,
          "pkg_tags hides other scripts unless all_scripts");
    t = call_tool(tool("pkg_show"), {{"id", "Mozilla.Firefox.DeveloperEdition"}});
    check(ok(t) && body(t)["builds"].size() == 4, "pkg_show lists a package's builds");
    t = call_tool(tool("pkg_logo"), {{"id", "voidtools.Everything"}});
    check(ok(t) && body(t)["data"] == tiny_png().toBase64().toStdString(), "pkg_logo");
    t = call_tool(tool("pkg_logos"), {{"enabled", false}});
    check(ok(t) && body(t)["third_party_logos"] == false && !service.third_party_logos(),
          "pkg_logos turns site icons off");
    t = call_tool(tool("pkg_show"), {{"id", "voidtools.Everything"}});
    check(ok(t) && body(t)["origin"] == "index", "pkg_show works with Windows off");
    t = call_tool(tool("pkg_search"), {{"query", "7zip"}, {"all", true}});
    check(ok(t) && body(t).dump().find("7zip.7zip") != std::string::npos,
          "pkg_search all with Windows off");
    g_web = before;
}

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("lsw-manager-test"));
    // lsw pkg logos reads and writes the manager's settings: keep them in a scratch folder.
    QTemporaryDir settings;
    qputenv("XDG_CONFIG_HOME", settings.path().toLocal8Bit());
    parse_tests();
    old_forms_tests();
    cli_tests();
    mcp_tests();
    catalog_frontend_tests();
    std::printf("%s\n", g_failures == 0 ? "PASS" : "FAILED");
    return g_failures == 0 ? 0 : 1;
}
