#include "fake_agent.hpp"
#include "fake_fetcher.hpp"
#include "packages_frame.hpp"
#include "lsw/host/link/agent_rpc_client.hpp"
#include "lsw/host/manager/nav_rail.hpp"
#include "lsw/host/manager/package_views.hpp"
#include "lsw/host/manager/package_widgets.hpp"
#include "lsw/host/manager/packages_page.hpp"
#include "lsw/host/services/packages_service.hpp"
#include "lsw/host/ui/segmented_control.hpp"
#include "lsw/host/ui/theme.hpp"
#include "lsw/host/ui/widgets.hpp"

#include <QApplication>
#include <QBuffer>
#include <QComboBox>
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
using lsw::host::manager::PackageTile;
using lsw::host::services::PackagesService;
using lsw::host::ui::Theme;
using lsw::host::ui::Widgets;
using nlohmann::json;
using View = PackagesPage::View;
using pkg_frame::button;
using pkg_frame::find;
using pkg_frame::Frame;
using pkg_frame::frame_page;
using pkg_frame::settle;
using pkg_frame::shoot;
using pkg_frame::wait_for;

namespace {

int g_failures = 0;

void check(bool ok, const std::string& label) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", label.c_str());
    if (!ok) {
        ++g_failures;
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
    check(page.summary().isEmpty() && page.status_facts().isEmpty(),
          "with Windows off the bars add nothing: the banner says it");
    check(page.queue_command()->isHidden(), "an empty queue shows no command");
    {
        bool latest = false;
        for (const auto* label : page.findChildren<QLabel*>()) {
            latest = latest || label->text() == QLatin1String("latest");
        }
        check(!latest, "the picks say no \"latest\"");
    }
    check(page.search_field()->isVisible(), "Discover shows with Windows off");
    shoot(frame, shots, QStringLiteral("packages-0-windows-off"));
    page.show_view(View::Installed);
    shoot(frame, shots, QStringLiteral("packages-0-installed-windows-off"));
    page.show_view(View::Discover);

    rpc.set_target(1, agent.port());
    service.set_online(true);
    check(wait_for([&] { return service.installed_loaded() && service.status().available; }),
          "online, the page reads status and installed");
    check(page.summary().isEmpty() &&
              page.status_facts() == QStringList{QStringLiteral("winget 1.9.25200 in Windows")},
          "online, only the status bar names winget's version");

    auto cards = page.findChildren<PackageCard*>();
    check(cards.size() == 45, "Discover shows the 45 catalog cards");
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

    // A press anywhere on the search field, its icon or the / key too, types into it.
    {
        auto* field = page.findChild<lsw::host::manager::SearchField*>();
        page.window()->activateWindow();
        settle();
        page.setFocus();
        // The places outside the text box itself: the icon, the / key, the border.
        for (const QPoint at : {QPoint(12, field->height() / 2), QPoint(field->width() - 14, 4),
                                QPoint(field->width() / 2, 0)}) {
            page.setFocus();
            settle();
            QMouseEvent press(QEvent::MouseButtonPress, QPointF(at), field->mapToGlobal(QPointF(at)),
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            check(field->childAt(at) == nullptr, "nothing but the field is under it");
            QCoreApplication::sendEvent(field, &press);
            settle();
            check(field->edit()->hasFocus(),
                  QStringLiteral("a press at %1,%2 of the search field focuses it")
                      .arg(at.x())
                      .arg(at.y())
                      .toStdString()
                      .c_str());
        }
    }

    // A click on a Discover card's body opens its details; a click on its + queues it.
    {
        auto* notion = find<PackageCard>(
            &page, [](PackageCard* c) { return c->id() == "Notion.Notion"; });
        const auto click = [](QWidget* w, QPoint at) {
            QMouseEvent press(QEvent::MouseButtonPress, QPointF(at), w->mapToGlobal(QPointF(at)),
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QMouseEvent release(QEvent::MouseButtonRelease, QPointF(at),
                                w->mapToGlobal(QPointF(at)), Qt::LeftButton, Qt::NoButton,
                                Qt::NoModifier);
            QCoreApplication::sendEvent(w, &press);
            QCoreApplication::sendEvent(w, &release);
        };
        QString opened;
        QString toggled;
        const auto c1 = QObject::connect(notion, &PackageCard::opened,
                                         [&](const QString& id) { opened = id; });
        const auto c2 = QObject::connect(notion, &PackageCard::toggled,
                                         [&](const QString& id) { toggled = id; });
        click(notion, QPoint(notion->width() / 3, notion->height() - 8));
        check(opened == "Notion.Notion" && toggled.isEmpty(),
              "a click on a card's body opens its details, without queueing it");
        opened.clear();
        QWidget* mark = notion->mark();
        click(notion, mark->mapTo(notion, mark->rect().center()));
        check(toggled == "Notion.Notion" && opened.isEmpty(), "a click on its + queues it");
        QObject::disconnect(c1);
        QObject::disconnect(c2);
        settle();
        check(service.queued(QStringLiteral("Notion.Notion")), "and the page queued it");
        // The cards are made again when the queue changes.
        notion = find<PackageCard>(&page,
                                   [](PackageCard* c) { return c->id() == "Notion.Notion"; });
        mark = notion->mark();
        click(notion, mark->mapTo(notion, mark->rect().center()));
        settle();
        check(!service.queued(QStringLiteral("Notion.Notion")), "a second click takes it out");
        if (page.details()->isVisible()) {
            Q_EMIT page.details()->back_requested();
            settle();
        }
    }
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
    check(page.updates()->table()->rowCount() == 6, "Updates lists the six with an update");
    check(page.updates()->findChild<lsw::host::ui::SegmentedControl*>() == nullptr,
          "Updates has no Installed filters");
    page.updates()->select(
        {QStringLiteral("Adobe.CreativeCloud"), QStringLiteral("Logitech.GHUB")});
    shoot(frame, shots, QStringLiteral("packages-5-updates"));
    auto* all = find<QPushButton>(
        &page, [](QPushButton* b) { return b->isVisible() && b->text() == "Update all 6"; });
    check(all != nullptr, "Update all counts the updates");
    if (all != nullptr) {
        all->click();
        check(wait_for([&] { return last(agent, "pkg_start")["ops"][0]["id"] == "*"; }),
              "Update all is upgrade --all");
        check(wait_for([&] { return page.view() == View::Activity; }),
              "and then shows Activity");
    }
    page.show_view(View::Installed);
    settle(200);
    shoot(frame, shots, QStringLiteral("packages-5a-installed"));
    check(page.installed()->table()->isColumnHidden(3), "Installed shows no Available column");
    check(find<QPushButton>(page.installed(),
                            [](QPushButton* b) { return b->text().startsWith("Update"); }) ==
              nullptr,
          "Installed offers no updates: that is the Updates tab");
    page.installed()->set_shown(PackagesService::Shown::Updates);
    check(page.installed()->shown() != PackagesService::Shown::Updates,
          "Installed cannot be turned into Updates");
    page.installed()->set_shown(PackagesService::Shown::NotFromWinget);
    settle(200);
    check(page.installed()->table()->rowCount() == 2, "Not from winget lists the ARP entries");
    check(page.view() == View::Installed, "an Installed filter keeps the Installed tab");
    shoot(frame, shots, QStringLiteral("packages-5b-not-from-winget"));
    page.show_view(View::Updates);
    settle(200);
    check(page.updates()->table()->rowCount() == 6 && page.installed()->shown() ==
                                                          PackagesService::Shown::NotFromWinget,
          "Updates and Installed keep their own lists");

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
    web->answer_file(
        cdn + QStringLiteral(
                  "packages/Mozilla.Firefox.DeveloperEdition/a5e25d3f/versionData.mszyml"),
        fixture(QStringLiteral("Mozilla.Firefox.DeveloperEdition.versionData.mszyml")));
    web->answer_file(cdn + QStringLiteral("manifests/m/Mozilla/Firefox/DeveloperEdition/162.0/3590"),
                     fixture(QStringLiteral("Mozilla.Firefox.DeveloperEdition.manifest.yaml")));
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
    // The rows behind the cards (a card's label may be elided to its width).
    const auto names = [browse] {
        QStringList out;
        for (const auto& row : browse->page().rows) {
            out << row.name;
        }
        return out;
    };
    const QStringList shown_names = names();
    check(shown_names.contains(QStringLiteral("Mozilla Firefox")) &&
              shown_names.contains(QStringLiteral("Firefox Developer Edition")) &&
              std::none_of(shown_names.begin(), shown_names.end(),
                           [](const QString& n) { return n.endsWith(QStringLiteral(")")); }),
          "cards name a package without its build, (en-US) and the like");
    check(std::count_if(shown_names.begin(), shown_names.end(),
                        [](const QString& n) { return n.contains(QStringLiteral("Developer")); }) ==
              1,
          "and its language and installer builds have no cards of their own");
    const auto tag_chips = [&page] {
        QStringList out;
        for (auto* chip : page.browse()->findChildren<QAbstractButton*>()) {
            if (chip->isVisible() && chip->property("letter").isNull()) {
                out << chip->text();
            }
        }
        return out;
    };
    check(wait_for([&] { return tag_chips().contains(QStringLiteral("gecko")); }),
          "Browsers has its tag chips");
    const QStringList chips_shown = tag_chips();
    check(std::all_of(chips_shown.begin(), chips_shown.end(), &PackagesService::readable_tag) &&
              !chips_shown.contains(QStringLiteral("浏览器")),
          "none in another script than the UI's");
    check(!(chips_shown.contains(QStringLiteral("web-browser")) &&
            chips_shown.contains(QStringLiteral("webbrowser"))),
          "and one chip for web-browser and webbrowser");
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
    auto* everything =
        find<PackageCard>(&page, [](PackageCard* c) { return c->id() == "voidtools.Everything"; });
    service.set_third_party_logos(false);
    check(wait_for([&] { return everything != nullptr && !everything->tile()->has_icon(); }),
          "turning site icons off takes the site icon off a card on screen");
    service.set_third_party_logos(true);
    // Offscreen nothing paints by itself: a grab stands for the screen showing the card.
    check(wait_for([&] {
              if (everything == nullptr) {
                  return false;
              }
              (void)everything->grab();
              return everything->tile()->has_icon();
          }),
          "and on brings it back");
    QPixmap logo = LogoBook::pixmap_of(red_png());
    check(!logo.isNull() && logo.width() == 32, "a logo decodes");
    {
        // A tile never painted (a card further down the page) gets its logo too, asked behind
        // the ones on screen.
        LogoBook book(service);
        PackageTile hidden(PackageTile::Size::Medium, QStringLiteral("Everything"),
                           QStringLiteral("#336699"));
        book.apply(&hidden, QStringLiteral("voidtools.Everything"));
        check(wait_for([&] { return hidden.has_icon(); }),
              "a card off screen gets its logo without being painted");
        check(book.in_flight() == 0 && book.queued() == 0, "and the book is idle after");
    }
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

    // A package with builds: its details pick one, and the queue and Install take its id.
    page.open_details(QStringLiteral("Mozilla.Firefox.DeveloperEdition"));
    check(wait_for([&] {
              return page.details()->details().has_value() &&
                     page.details()->details()->builds.size() == 4 &&
                     page.details()->build_box() != nullptr;
          }),
          "details of Firefox Developer Edition offer its four builds");
    if (QComboBox* builds = page.details()->build_box()) {
        check(builds->count() == 4 && builds->currentData().toString() ==
                                          QStringLiteral("Mozilla.Firefox.DeveloperEdition") &&
                  builds->itemText(0) == QStringLiteral("English (United States)") &&
                  builds->itemText(3) == QStringLiteral("German"),
              "named as people say them, the one shown picked");
        shoot(frame, shots, QStringLiteral("packages-10-details-builds"));
        builds->setCurrentIndex(3);
        Q_EMIT builds->activated(3);
        check(wait_for([&] {
                  return page.details()->id() ==
                         QStringLiteral("Mozilla.Firefox.DeveloperEdition.de");
              }),
              "picking German shows the German build");
        check(page.details()->terminal_command().contains(
                  QStringLiteral("Mozilla.Firefox.DeveloperEdition.de")),
              "whose command installs it");
    }

    // With Windows off the queue's button says it starts Windows, in full, at the page's
    // narrowest and at common widths.
    page.show_view(View::Discover);
    service.add_to_queue({QStringLiteral("Mozilla.Firefox.DeveloperEdition.de"), {}, {}});
    service.add_to_queue({QStringLiteral("VideoLAN.VLC"), {}, {}});
    for (const int width : {frame.window.minimumSizeHint().width(), 1000, 1280, 1920}) {
        frame.window.resize(width, 760);
        settle(150);
        QPushButton* go = page.install_button();
        check(go->text() == QStringLiteral("Start Windows and install 3") &&
                  go->width() >= go->sizeHint().width() && go->toolTip().isEmpty(),
              "at " + std::to_string(width) + " px the install button shows all of " +
                  go->text().toStdString());
    }
    shoot(frame, shots, QStringLiteral("packages-11-queue-windows-off"));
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
