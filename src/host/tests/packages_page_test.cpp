#include "fake_agent.hpp"
#include "fake_fetcher.hpp"
#include "lsw/host/link/agent_rpc_client.hpp"
#include "lsw/host/manager/nav_rail.hpp"
#include "lsw/host/manager/package_views.hpp"
#include "lsw/host/manager/package_widgets.hpp"
#include "lsw/host/manager/packages_page.hpp"
#include "lsw/host/services/packages_service.hpp"
#include "lsw/host/ui/theme.hpp"
#include "lsw/host/ui/widgets.hpp"

#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QElapsedTimer>
#include <QHBoxLayout>
#include <QImage>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QThread>
#include <QVBoxLayout>
#include <algorithm>
#include <cstdio>
#include <functional>

using lsw::host::link::AgentRpcClient;
using lsw::host::manager::LogoBook;
using lsw::host::manager::NavRail;
using lsw::host::manager::PackageCard;
using lsw::host::manager::PackagesBrowseView;
using lsw::host::manager::PackagesPage;
using lsw::host::services::PackagesService;
using lsw::host::ui::Theme;
using lsw::host::ui::Widgets;
using nlohmann::json;
using View = PackagesPage::View;

namespace {

int g_failures = 0;

void check(bool ok, const std::string& label) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", label.c_str());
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
        QApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
    }
    return true;
}

void settle(int ms = 150) {
    wait_for([] { return false; }, ms);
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

json item(const std::string& id, const std::string& name, const std::string& state,
          json extra = json::object()) {
    json out = {{"id", id},
                {"name", name},
                {"action", "install"},
                {"version", nullptr},
                {"state", state},
                {"bytes", nullptr},
                {"total_bytes", nullptr},
                {"message", nullptr},
                {"exit_code", nullptr},
                {"hresult", nullptr}};
    out.update(extra);
    return out;
}

json jobs_json() {
    return json::array({
        {{"job", "j2"},
         {"origin", "manager"},
         {"scope", nullptr},
         {"started_at",
          QDateTime::currentDateTimeUtc().addSecs(-300).toString(Qt::ISODate).toStdString()},
         {"finished_at", nullptr},
         {"items", json::array({
                       item("Logitech.GHUB", "Logitech G HUB", "done",
                            {{"version", "2024.9"},
                             {"started_at", "2026-12-01T14:00:00Z"},
                             {"finished_at", "2026-12-01T14:00:52Z"}}),
                       item("Microsoft.Office", "Microsoft 365 Apps", "installing",
                            {{"message",
                              "Office setup is downloading Word, Excel, PowerPoint and Outlook"}}),
                       item("Adobe.CreativeCloud", "Adobe Creative Cloud", "downloading",
                            {{"version", "6.4.0.361"},
                             {"bytes", 291000000},
                             {"total_bytes", 469000000},
                             {"bytes_per_second", 24000000}}),
                       item("Amazon.Kindle", "Kindle", "queued"),
                   })}},
        {{"job", "j1"},
         {"origin", "cli"},
         {"scope", "machine"},
         {"started_at",
          QDateTime::currentDateTimeUtc().addDays(-1).toString(Qt::ISODate).toStdString()},
         {"finished_at", QDateTime::currentDateTimeUtc()
                             .addDays(-1)
                             .addSecs(120)
                             .toString(Qt::ISODate)
                             .toStdString()},
         {"items",
          json::array({
              item("Corsair.iCUE.5", "Corsair iCUE 5", "restart_needed",
                   {{"version", "5.21"},
                    {"exit_code", 3010},
                    {"message", "Installed. Windows must restart to finish (exit code 3010)."}}),
              item("Spotify.Spotify", "Spotify", "failed",
                   {{"reason", "refuses_elevation"},
                    {"message", "Le programme d'installation refuse de s'exécuter en tant "
                                "qu'administrateur"}}),
              item("Microsoft.Teams", "Microsoft Teams", "failed",
                   {{"reason", "in_use"}, {"message", "Microsoft Teams is running"}}),
              item("ElectronicArts.EADesktop", "EA app", "done",
                   {{"version", "13.371"},
                    {"started_at", "2026-12-01T13:00:00Z"},
                    {"finished_at", "2026-12-01T13:01:12Z"}}),
              item("Microsoft.OneDrive", "OneDrive", "done", {{"reason", "up_to_date"}}),
          })}},
    });
}

void serve(FakeAgent& agent) {
    agent.on("pkg_status", [](const json&) {
        return json{{"available", true},
                    {"winget_version", "1.9.25200"},
                    {"sources", json::array({{{"name", "winget"},
                                              {"refreshed_at", QDateTime::currentDateTimeUtc()
                                                                   .addSecs(-240)
                                                                   .toString(Qt::ISODate)
                                                                   .toStdString()}},
                                             {{"name", "msstore"},
                                              {"refreshed_at", QDateTime::currentDateTimeUtc()
                                                                   .addSecs(-240)
                                                                   .toString(Qt::ISODate)
                                                                   .toStdString()}}})},
                    {"reason", nullptr}};
    });
    agent.on("pkg_list", [](const json&) {
        const auto row = [](const char* id, const char* name, const char* have, const char* up,
                            const char* source, json pin = nullptr, bool managed = true) {
            return json{{"id", id},
                        {"name", name},
                        {"installed", have},
                        {"available", up == nullptr ? json(nullptr) : json(up)},
                        {"source", source == nullptr ? json(nullptr) : json(source)},
                        {"pinned", pin},
                        {"managed", managed}};
        };
        return json{{"packages",
                     json::array({
                         row("Adobe.CreativeCloud", "Adobe Creative Cloud", "6.3.0.207",
                             "6.4.0.361", "winget"),
                         row("Logitech.GHUB", "Logitech G HUB", "2024.8", "2024.9", "winget"),
                         row("Microsoft.Office", "Microsoft 365 Apps", "16.0.18129", "16.0.18227",
                             "winget"),
                         row("ElectronicArts.EADesktop", "EA app", "13.365", "13.371", "winget"),
                         row("Microsoft.VCRedist.2015+.x64",
                             "Microsoft Visual C++ 2015-2022 Redistributable (x64)",
                             "14.40.33810.0", "14.42.34433.0", "winget"),
                         row("9NKSQGP7F2NH", "WhatsApp", "2.2449.4", "2.2450.6", "msstore"),
                         row("Corsair.iCUE.5", "Corsair iCUE 5", "5.19", "5.21", "winget",
                             {{"version", "5.19"}}),
                         row("Microsoft.Teams", "Microsoft Teams", "24335.206", nullptr, "winget"),
                         row("Microsoft.OneDrive", "OneDrive", "24.226", nullptr, "winget"),
                         row("ARP\\Machine\\X64\\LSW Agent", "LSW guest agent", "0.3.3", nullptr,
                             nullptr, nullptr, false),
                         row("ARP\\Machine\\X64\\Photoshop", "Adobe Photoshop 2025", "26.2",
                             nullptr, nullptr, nullptr, false),
                     })}};
    });
    agent.on("pkg_jobs", [](const json& p) {
        json all = jobs_json();
        if (p.contains("job")) {
            for (const auto& job : all) {
                if (job["job"] == p["job"]) {
                    return json{{"jobs", json::array({job})}};
                }
            }
            return json{{"jobs", json::array({all[0]})}};
        }
        return json{{"jobs", all}};
    });
    agent.on("pkg_job_log", [](const json&) {
        return json{{"text", "Found Microsoft 365 Apps for enterprise [Microsoft.Office]\n"
                             "This application is licensed to you by its owner.\n"
                             "Downloading https://officecdn.microsoft.com/pr/wsus/setup.exe\n"
                             "Successfully verified installer hash\nStarting package install...\n"},
                    {"next_offset", 300},
                    {"done", false}};
    });
    agent.on("pkg_show", [](const json& p) {
        return json{
            {"id", p.value("id", std::string{})},
            {"name", "Adobe Creative Cloud"},
            {"publisher", "Adobe"},
            {"version", "6.4.0.361"},
            {"description", "The Creative Cloud desktop app. It signs in to your Adobe account and "
                            "installs and updates the apps your plan covers: Photoshop, "
                            "Illustrator, Premiere Pro, Lightroom, After Effects and the rest."},
            {"license", "Proprietary, needs an Adobe account"},
            {"homepage", "https://www.adobe.com/creativecloud.html"},
            {"release_notes_url", "https://helpx.adobe.com/creative-cloud/release-note.html"},
            {"installer_type", "exe"},
            {"architectures", {"x64"}},
            {"scopes", {"machine"}},
            {"requires_elevation", true},
            {"tags", {"photoshop", "illustrator", "premiere", "lightroom", "after-effects"}},
            {"dependencies",
             json::array({{{"id", "Microsoft.VCRedist.2015+.x64"}, {"installed", true}}})},
            {"versions", {"6.4.0.361", "6.3.0.207", "6.2.0.554", "6.1.0.587", "6.0.0.570", "5.11"}},
            {"installed", {{"version", "6.3.0.207"}, {"scope", "machine"}, {"source", "winget"}}},
            {"pinned", nullptr}};
    });
    agent.on("pkg_search", [](const json&) {
        return json{{"results", json::array({{{"id", "Mozilla.Firefox"},
                                              {"name", "Mozilla Firefox"},
                                              {"version", "133.0"},
                                              {"source", "winget"}},
                                             {{"id", "Adobe.CreativeCloud"},
                                              {"name", "Adobe Creative Cloud"},
                                              {"version", "6.4.0.361"},
                                              {"source", "winget"}},
                                             {{"id", "XP8LFCZM790F6B"},
                                              {"name", "Visual Studio Code"},
                                              {"version", "Unknown"},
                                              {"source", "msstore"}}})}};
    });
    agent.on("pkg_start", [](const json&) { return json{{"job", "j3"}}; });
    agent.on("pkg_cancel", [](const json&) { return json::object(); });
    agent.on("pkg_pin", [](const json&) { return json::object(); });
    agent.on("pkg_bootstrap", [](const json&) { return json{{"job", "boot"}}; });
}

struct Frame {
    QWidget window;
    NavRail* rail = nullptr;
    QLabel* title = nullptr;
    QLabel* detail = nullptr;
    QLabel* status = nullptr;
    PackagesPage* page = nullptr;
};

void frame_page(Frame& frame, PackagesService& service) {
    auto* columns = new QHBoxLayout(&frame.window);
    columns->setContentsMargins(0, 0, 0, 0);
    columns->setSpacing(0);
    frame.rail = new NavRail;
    frame.rail->set_identity(
        QStringLiteral("lsw"),
        QStringLiteral(
            "Windows 11 Pro 26200\n8 cores · 8 GiB · 60 GiB\nAMD Radeon RX 9070 XT +1 render"));
    frame.rail->set_agent_online(true);
    frame.rail->set_running(true);
    frame.rail->set_guest_provisioned(true);
    frame.rail->set_current(NavRail::Page::Packages);
    columns->addWidget(frame.rail);
    auto* right = new QWidget;
    auto* column = new QVBoxLayout(right);
    column->setContentsMargins(0, 0, 0, 0);
    column->setSpacing(0);
    auto* bar = new QWidget;
    Theme::surface(bar, Theme::Role::kContentBar);
    auto* bar_row = new QHBoxLayout(bar);
    bar_row->setContentsMargins(14, 9, 14, 9);
    bar_row->setSpacing(10);
    frame.title = new QLabel(QStringLiteral("Packages"));
    QFont font = frame.title->font();
    font.setPixelSize(14);
    font.setWeight(QFont::DemiBold);
    frame.title->setFont(font);
    frame.detail = Widgets::meta({});
    bar_row->addWidget(frame.title);
    bar_row->addWidget(frame.detail);
    bar_row->addStretch(1);
    frame.page = new PackagesPage(service);
    bar_row->addWidget(frame.page->bar_actions());
    column->addWidget(bar);
    column->addWidget(frame.page, 1);
    auto* strip = new QWidget;
    Theme::surface(strip, Theme::Role::kStatusStrip);
    auto* strip_row = new QHBoxLayout(strip);
    strip_row->setContentsMargins(14, 5, 14, 5);
    frame.status = Widgets::meta({});
    strip_row->addWidget(frame.status, 1);
    column->addWidget(strip);
    columns->addWidget(right, 1);
    const auto refresh = [&frame] {
        frame.detail->setText(frame.page->summary());
        frame.status->setText(frame.page->status_facts().join(QStringLiteral("   │   ")));
    };
    QObject::connect(frame.page, &PackagesPage::summary_changed, frame.page, refresh);
    QObject::connect(&service, &PackagesService::installed_changed, frame.rail, [&frame, &service] {
        frame.rail->set_package_updates(service.update_count());
    });
    refresh();
    frame.window.resize(1180, 760);
    frame.window.show();
}

void shoot(Frame& frame, const QString& dir, const QString& name) {
    if (dir.isEmpty()) {
        return;
    }
    settle(250);
    frame.window.grab().save(QDir(dir).filePath(name + QStringLiteral(".png")));
}

template<typename T>
T* find(QWidget* root, const std::function<bool(T*)>& pick) {
    for (T* widget : root->findChildren<T*>()) {
        if (pick(widget)) {
            return widget;
        }
    }
    return nullptr;
}

QPushButton* button(QWidget* root, const QString& text) {
    return find<QPushButton>(root,
                             [&](QPushButton* b) { return b->isVisible() && b->text() == text; });
}

void page_tests(const QString& shots) {
    QTemporaryDir config;
    FakeAgent agent;
    serve(agent);
    AgentRpcClient rpc;
    PackagesService service(
        rpc, QDir(config.path()).filePath(QStringLiteral("packs")),
        PackagesService::HostCatalog{QDir(config.path()).filePath(QStringLiteral("cache-packs")),
                                     std::make_shared<FakeFetcher>()});
    service.set_user_name(QStringLiteral("lsw"));
    {
        lsw::host::services::pkg::Pack work{
            QStringLiteral("Work laptop"),
            QStringLiteral("Everything the work Windows had on 1 Dec, saved from Installed."),
            {}};
        for (const char* id : {"Microsoft.Office", "Microsoft.Teams", "Adobe.Acrobat.Reader.64-bit",
                               "Microsoft.PowerBI", "Microsoft.OneDrive", "Notion.Notion",
                               "voidtools.Everything", "ShareX.ShareX", "RARLab.WinRAR"}) {
            work.packages.push_back({QString::fromLatin1(id), {}, {}});
        }
        (void)service.create_pack(work);
        (void)service.create_pack(
            {QStringLiteral("Desk setup"),
             QStringLiteral("Saved from the queue: the peripherals on this desk."),
             {{QStringLiteral("Logitech.GHUB"), {}, {}},
              {QStringLiteral("Elgato.StreamDeck"), {}, {}},
              {QStringLiteral("Elgato.WaveLink"), {}, {}},
              {QStringLiteral("Corsair.iCUE.5"), {}, {}}}});
    }

    Frame frame;
    frame_page(frame, service);
    PackagesPage& page = *frame.page;
    check(page.summary().contains("Windows is off"), "with Windows off the page says so");
    check(page.search_field()->isVisible(), "Discover shows with Windows off");
    shoot(frame, shots, QStringLiteral("packages-0-windows-off"));
    page.show_view(View::Installed);
    shoot(frame, shots, QStringLiteral("packages-0-installed-windows-off"));
    page.show_view(View::Discover);

    rpc.set_target(1, agent.port());
    service.set_online(true);
    check(wait_for([&] { return service.installed_loaded() && service.status().available; }),
          "online, the page reads status and installed");
    check(page.summary().contains("winget 1.9.25200"), "the bar shows winget's version");

    auto cards = page.findChildren<PackageCard*>();
    check(cards.size() == 44, "Discover shows the 44 catalog cards");
    auto* office =
        find<PackageCard>(&page, [](PackageCard* c) { return c->id() == "Microsoft.Office"; });
    Q_EMIT office->toggled(office->id());
    settle();
    auto* acrobat = find<PackageCard>(
        &page, [](PackageCard* c) { return c->id() == "Adobe.Acrobat.Reader.64-bit"; });
    Q_EMIT acrobat->toggled(acrobat->id());
    settle();
    auto* ghub =
        find<PackageCard>(&page, [](PackageCard* c) { return c->id() == "Logitech.GHUB"; });
    Q_EMIT ghub->toggled(ghub->id());
    settle();
    check(service.queue().size() == 3, "clicking cards queues them in the service");
    check(page.queue_command()->command() == service.queue_request().command_line() &&
              page.queue_command()->command().startsWith("lsw pkg install Microsoft.Office"),
          "the queue's command is the service's own CLI words");
    check(page.install_button()->text() == "Install 1, update 2",
          "the button counts installs and updates");
    shoot(frame, shots, QStringLiteral("packages-1-discover"));

    page.search_field()->edit()->clear();
    page.set_category(QStringLiteral("Hardware"));
    settle();
    check(page.findChildren<PackageCard*>().size() == 16, "the Hardware chip shows its 16");
    shoot(frame, shots, QStringLiteral("packages-2-hardware"));
    page.set_category({});

    page.search_field()->edit()->setText(QStringLiteral("adobe"));
    settle();
    check(page.findChildren<PackageCard*>().size() == 2, "typing searches the catalog at once");
    shoot(frame, shots, QStringLiteral("packages-2b-search"));
    page.search_field()->edit()->setText(QStringLiteral("firefox"));
    settle();
    page.search_winget();
    check(wait_for([&] { return agent.count("pkg_search") == 1; }),
          "Search all of winget asks winget");
    settle(300);
    check(find<PackageCard>(&page, [](PackageCard* c) { return c->id() == "Mozilla.Firefox"; }) !=
              nullptr,
          "winget's hits show as cards");
    shoot(frame, shots, QStringLiteral("packages-3-search-winget"));
    page.search_field()->edit()->clear();

    const int starts = agent.count("pkg_start");
    page.install_button()->click();
    check(wait_for([&] { return agent.count("pkg_start") == starts + 1; }),
          "Install starts one job");
    const json start = last(agent, "pkg_start");
    check(start["ops"].size() == 3 && start["origin"] == "manager", "with every queued package");
    check(wait_for([&] { return page.view() == View::Activity; }), "and shows Activity");
    check(service.queue().isEmpty(), "the queue empties once the job starts");
    wait_for([&] { return service.jobs().size() >= 2; });
    settle(300);
    shoot(frame, shots, QStringLiteral("packages-6-activity"));
    auto* retry =
        find<QPushButton>(&page, [](QPushButton* b) { return b->text() == "Retry as lsw"; });
    check(retry != nullptr,
          "an item whose reason is refuses_elevation offers Retry as lsw, in any language");
    const auto shows = [&](const QString& text) {
        return find<QLabel>(&page, [&](QLabel* l) {
                   return l->isVisible() && l->text() == text;
               }) != nullptr;
    };
    check(shows(QStringLiteral("Installed 2024.9 in 52 s")), "a done item says how long it took");
    check(shows(QStringLiteral("291 of 469 MB · 24 MB/s")), "a download shows its speed");
    check(shows(QStringLiteral("Close Microsoft Teams in Windows and retry.")),
          "in_use shows its hint");
    check(shows(QStringLiteral("Already up to date")) &&
              find<QLabel>(&page, [](QLabel* l) { return l->text().contains("Nothing to do"); }) !=
                  nullptr,
          "up_to_date reads as success");
    if (retry != nullptr) {
        retry->click();
        check(wait_for(
                  [&] { return last(agent, "pkg_start").value("scope", std::string{}) == "user"; }),
              "Retry as lsw retries with scope user");
    }
    // Retry rebuilds the job list; the button is back once the rebuild has run.
    check(wait_for([&] { return button(&page, "Restart Windows") != nullptr; }),
          "restart_needed offers Restart Windows");
    check(wait_for([&] {
              return page.activity()->log()->toPlainText().contains("Starting package install");
          }),
          "the log pane shows the item's winget output");

    page.open_details(QStringLiteral("Adobe.CreativeCloud"));
    check(wait_for([&] { return agent.count("pkg_show") >= 1; }), "details ask winget");
    settle(300);
    check(page.details()->terminal_command() == "lsw pkg install Adobe.CreativeCloud",
          "Same from a terminal is the CLI's syntax");
    shoot(frame, shots, QStringLiteral("packages-4-details"));

    page.show_view(View::Updates);
    settle(200);
    check(page.installed()->table()->rowCount() == 6, "Updates lists the six with an update");
    page.installed()->select(
        {QStringLiteral("Adobe.CreativeCloud"), QStringLiteral("Logitech.GHUB")});
    shoot(frame, shots, QStringLiteral("packages-5-updates"));
    auto* all = find<QPushButton>(
        &page, [](QPushButton* b) { return b->isVisible() && b->text() == "Update all 6"; });
    check(all != nullptr, "Update all counts the updates");
    if (all != nullptr) {
        all->click();
        check(wait_for([&] { return last(agent, "pkg_start")["ops"][0]["id"] == "*"; }),
              "Update all is upgrade --all");
    }
    page.installed()->set_shown(PackagesService::Shown::NotFromWinget);
    settle(200);
    check(page.installed()->table()->rowCount() == 2, "Not from winget lists the ARP entries");
    shoot(frame, shots, QStringLiteral("packages-5b-not-from-winget"));

    page.show_view(View::Packs);
    settle(200);
    shoot(frame, shots, QStringLiteral("packages-7-packs"));
    auto* install_pack = button(&page, "Install 6");
    check(install_pack != nullptr, "a pack offers to install what it misses");
    if (install_pack != nullptr) {
        const int before = agent.count("pkg_start");
        install_pack->click();
        check(wait_for([&] { return agent.count("pkg_start") == before + 1; }) &&
                  last(agent, "pkg_start")["ops"].size() == 6,
              "Install n applies the pack: only what it misses");
    }

    FakeAgent old;
    AgentRpcClient old_rpc;
    old_rpc.set_target(1, old.port());
    PackagesService old_service(
        old_rpc, QDir(config.path()).filePath(QStringLiteral("old")),
        PackagesService::HostCatalog{QDir(config.path()).filePath(QStringLiteral("cache-old")),
                                     std::make_shared<FakeFetcher>()});
    Frame old_frame;
    frame_page(old_frame, old_service);
    old_service.set_online(true);
    check(wait_for([&] { return old_service.status().too_old; }), "an old agent is too old");
    settle(200);
    check(old_frame.page->summary().contains("too old"), "the page says LSW in Windows is too old");
    check(button(old_frame.page, "Update LSW in Windows") != nullptr, "and offers the update");
    bool update = false;
    QObject::connect(old_frame.page, &PackagesPage::update_requested, [&] { update = true; });
    button(old_frame.page, "Update LSW in Windows")->click();
    check(update, "which asks the manager for its Maintenance update");
    old_frame.page->show_view(View::Installed);
    shoot(old_frame, shots, QStringLiteral("packages-8-too-old"));

    FakeAgent bare;
    bare.on("pkg_status", [](const json&) {
        return json{{"available", false},
                    {"winget_version", nullptr},
                    {"sources", json::array()},
                    {"reason", "winget.exe is not installed (App Installer is missing)"}};
    });
    bare.on("pkg_bootstrap", [](const json&) { return json{{"job", "boot"}}; });
    bare.on("pkg_jobs", [](const json&) { return json{{"jobs", json::array()}}; });
    AgentRpcClient bare_rpc;
    bare_rpc.set_target(1, bare.port());
    PackagesService bare_service(
        bare_rpc, QDir(config.path()).filePath(QStringLiteral("bare")),
        PackagesService::HostCatalog{QDir(config.path()).filePath(QStringLiteral("cache-bare")),
                                     std::make_shared<FakeFetcher>()});
    Frame bare_frame;
    frame_page(bare_frame, bare_service);
    bare_service.set_online(true);
    check(wait_for([&] { return bare_service.status().known; }), "winget missing is known");
    bare_frame.page->show_view(View::Installed);
    settle(200);
    shoot(bare_frame, shots, QStringLiteral("packages-9-no-winget"));
    auto* bootstrap = button(bare_frame.page, "Install App Installer");
    check(bootstrap != nullptr, "winget missing offers Install App Installer");
    if (bootstrap != nullptr) {
        bootstrap->click();
        check(wait_for([&] { return bare.count("pkg_bootstrap") == 1; }),
              "which runs pkg_bootstrap");
    }
}

}  // namespace

QString fixture(const QString& name) {
    return QDir(QStringLiteral(LSW_WINGET_FIXTURES)).filePath(name);
}

QByteArray red_png() {
    QImage image(32, 32, QImage::Format_ARGB32);
    image.fill(QColor(0xe0, 0x40, 0x30));
    QByteArray out;
    QBuffer buffer(&out);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return out;
}

// Discover's Browse with Windows off: winget's index from a canned CDN, a page of cards, the
// tag chips, A–Z, Publishers, the pager, and a logo on Everything's card.
void browse_tests(const QString& shots) {
    QTemporaryDir config;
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
    icon.body = red_png();
    web->answer(
        lsw::host::services::winget::PackageLogos::favicon_url(QStringLiteral("voidtools.com")),
        icon);
    AgentRpcClient rpc;
    PackagesService service(
        rpc, QDir(config.path()).filePath(QStringLiteral("packs")),
        PackagesService::HostCatalog{QDir(config.path()).filePath(QStringLiteral("cache")), web});
    Frame frame;
    frame_page(frame, service);
    PackagesPage& page = *frame.page;
    PackagesBrowseView* browse = page.browse();
    page.set_browsing(true);
    check(wait_for([&] { return !browse->busy() && browse->page().total > 0; }),
          "Browse lists all of winget with Windows off");
    int variants = 0;
    for (const auto& entry : service.winget().index()->entries()) {
        variants += entry.variant ? 1 : 0;
    }
    check(variants > 0 && browse->page().total == 49 - variants && browse->page().pages == 1,
          "every package once, language builds folded");
    page.browse_to(QStringLiteral("browsers"));
    check(wait_for([&] { return !browse->busy() && browse->page().title == "Browsers"; }),
          "a category chip shows its packages");
    const int browsers = browse->page().total;
    auto chips = page.findChildren<QAbstractButton*>();
    const bool counted = std::any_of(chips.begin(), chips.end(), [&](QAbstractButton* chip) {
        return chip->isVisible() && chip->text() == QStringLiteral("Browsers") && chip->isChecked();
    });
    check(counted, "its chip is checked");
    auto* firefox =
        find<PackageCard>(&page, [](PackageCard* c) { return c->id() == "Mozilla.Firefox"; });
    check(firefox != nullptr && firefox->isVisible(), "Firefox has a card");
    if (firefox != nullptr) {
        Q_EMIT firefox->toggled(firefox->id());
        settle();
        check(service.queued(QStringLiteral("Mozilla.Firefox")), "a Browse card queues");
    }
    shoot(frame, shots, QStringLiteral("packages-7-browse"));
    browse->set_tag(QStringLiteral("privacy"));
    check(wait_for([&] { return !browse->busy() && browse->page().title.contains("privacy"); }),
          "a tag chip narrows the category");
    check(browse->page().total < browsers, "to fewer packages");
    page.browse_to(QStringLiteral("letters"));
    browse->show_letters(QStringLiteral("V"));
    check(wait_for([&] { return !browse->busy() && browse->page().title == "Starting with V"; }),
          "A–Z lists a letter");
    page.browse_to(QStringLiteral("publishers"));
    check(wait_for([&] {
              return !browse->busy() && find<QAbstractButton>(&page, [](QAbstractButton* c) {
                                            return c->isVisible() &&
                                                   c->text() == QStringLiteral("Microsoft");
                                        }) != nullptr;
          }),
          "Publishers lists the publishers");
    shoot(frame, shots, QStringLiteral("packages-8-publishers"));
    browse->show_publishers(QStringLiteral("voidtools"));
    check(wait_for([&] { return !browse->busy() && browse->page().total == 1; }),
          "a publisher's packages");
    check(wait_for([&] {
              auto* card = find<PackageCard>(
                  &page, [](PackageCard* c) { return c->id() == "voidtools.Everything"; });
              if (card == nullptr || card->tile() == nullptr) {
                  return false;
              }
              const QImage shot = card->tile()->grab().toImage();
              const QColor mid = shot.pixelColor(shot.width() / 2, shot.height() / 2);
              return mid.red() > 180 && mid.green() < 120;
          }),
          "Everything's card shows its logo");
    QPixmap logo = LogoBook::pixmap_of(red_png());
    check(!logo.isNull() && logo.width() == 32, "a logo decodes");
    page.browse_to({});
    browse->set_sort(PackagesService::Sort::Released);
    check(wait_for([&] { return !browse->busy(); }, 8000) && browse->error().isEmpty(),
          "sorting all of it by release date works");
    page.set_browsing(false);
    check(page.findChildren<PackageCard*>().size() >= 44, "LSW picks come back");
    page.open_details(QStringLiteral("voidtools.Everything"));
    check(wait_for([&] { return page.details()->details().has_value(); }),
          "details load with Windows off");
    check(page.details()->details()->origin == QStringLiteral("index"),
          "from the manifest on this computer");
    shoot(frame, shots, QStringLiteral("packages-9-details-windows-off"));
}

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    Theme::apply();
    const QString shots = qEnvironmentVariable("LSW_PKG_SHOTS");
    if (!shots.isEmpty()) {
        QDir().mkpath(shots);
    }
    page_tests(shots);
    browse_tests(shots);
    std::printf("%s\n", g_failures == 0 ? "PASS" : "FAILED");
    return g_failures == 0 ? 0 : 1;
}
