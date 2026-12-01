// Drives the Packages page against the real winget CDN and Google's favicon service, with
// Windows off: not a ctest test (it needs the network), a tool to run by hand.
//
//   LSW_LIVE_CACHE=<scratch dir> LSW_LIVE_SHOTS=<dir> QT_QPA_PLATFORM=offscreen \
//       lsw_host_packages_live
//
// It walks Discover's picks, Browse (every category, a tag, A–Z, Publishers, each sort, the
// pager, a search), a package's details, the logos switch and refresh, prints what each step
// asked of the network and how long it took, saves screenshots at several window sizes, then
// opens Browse again in a new session on the same cache to show what the cache saves.
//
// With LSW_LIVE_LOGOS=1 it times only the logos of Browse's first view and two categories,
// cold (the cache holding only the index), warm, without manifests and without images.

#include "lsw/host/link/agent_rpc_client.hpp"
#include "lsw/host/manager/package_views.hpp"
#include "lsw/host/manager/package_widgets.hpp"
#include "lsw/host/mcp/tools/package_tools.hpp"
#include "packages_frame.hpp"

#include <QAbstractButton>
#include <QComboBox>
#include <QHash>
#include <QLineEdit>
#include <QScrollArea>
#include <QScrollBar>
#include <QUrl>
#include <algorithm>
#include <cstdio>
#include <memory>
#include <thread>

using lsw::host::link::AgentRpcClient;
using lsw::host::manager::PackageCard;
using lsw::host::manager::PackagesBrowseView;
using lsw::host::services::winget::NetworkFetcher;
using lsw::host::services::winget::WebFetcher;
using pkg_frame::find;
using pkg_frame::Frame;
using pkg_frame::frame_page;
using pkg_frame::PackagesPage;
using pkg_frame::PackagesService;
using pkg_frame::settle;
using pkg_frame::wait_for;

namespace {

// The network fetcher, counting what is asked of each host and how many requests overlap.
class CountingFetcher final : public WebFetcher {
public:
    void get(const QUrl& url, const Headers& headers, QObject* context, Done done) override {
        ++asked_[url.host()];
        ++total_;
        ++in_flight_;
        peak_ = std::max(peak_, in_flight_);
        net_.get(url, headers, context, [this, done = std::move(done)](const Response& r) {
            --in_flight_;
            bytes_ += r.body.size();
            if (!r.ok()) {
                ++failed_;
            }
            http2_ += r.http2 ? 1 : 0;
            done(r);
        });
    }

    void reset() {
        asked_.clear();
        total_ = 0;
        failed_ = 0;
        http2_ = 0;
        bytes_ = 0;
        peak_ = in_flight_;
    }

    [[nodiscard]] int in_flight() const { return in_flight_; }

    [[nodiscard]] QString summary() const {
        QStringList hosts;
        for (auto it = asked_.cbegin(); it != asked_.cend(); ++it) {
            hosts << QStringLiteral("%1 %2").arg(it.key()).arg(it.value());
        }
        hosts.sort();
        return QStringLiteral(
                   "%1 requests (%2), %3 failed, %4 over HTTP/2, %5 KiB, at most %6 at once")
            .arg(total_)
            .arg(hosts.join(QStringLiteral(", ")))
            .arg(failed_)
            .arg(http2_)
            .arg(bytes_ / 1024)
            .arg(peak_);
    }

private:
    NetworkFetcher net_;
    QHash<QString, int> asked_;
    int total_ = 0;
    int failed_ = 0;
    int http2_ = 0;
    qint64 bytes_ = 0;
    int in_flight_ = 0;
    int peak_ = 0;
};

struct Run {
    Frame& frame;
    CountingFetcher& web;
    QString shots;
    int shot = 0;

    PackagesPage& page() const { return *frame.page; }

    PackagesBrowseView& browse() const { return *frame.page->browse(); }

    // Waits for the network to go quiet: nothing in flight for half a second.
    qint64 idle(int timeout_ms = 120000) const {
        QElapsedTimer timer;
        timer.start();
        QElapsedTimer quiet;
        quiet.start();
        while (timer.elapsed() < timeout_ms) {
            QApplication::processEvents(QEventLoop::AllEvents, 20);
            if (web.in_flight() > 0) {
                quiet.restart();
            } else if (quiet.elapsed() > 500) {
                return timer.elapsed() - 500;
            }
        }
        return -1;
    }

    void snap(const QString& name) {
        if (shots.isEmpty()) {
            return;
        }
        settle(200);
        const QString file =
            QDir(shots).filePath(QStringLiteral("%1-%2-%3x%4.png")
                                     .arg(++shot, 2, 10, QLatin1Char('0'))
                                     .arg(name)
                                     .arg(frame.window.width())
                                     .arg(frame.window.height()));
        frame.window.grab().save(file);
    }

    // One step: what it asked of the network, when the page had its answer and when the
    // network went quiet (the logos).
    void step(const QString& name, const std::function<void()>& act,
              const std::function<bool()>& ready = {}) {
        web.reset();
        QElapsedTimer timer;
        timer.start();
        act();
        const bool got = !ready || wait_for(ready, 120000);
        const qint64 shown = timer.elapsed();
        const qint64 quiet = idle();
        std::printf("%-34s %s in %lld ms, network quiet at %lld ms: %s\n", qPrintable(name),
                    got ? "answered" : "NO ANSWER", shown, quiet, qPrintable(web.summary()));
        std::fflush(stdout);
        snap(name);
    }

    bool browsed() const { return !browse().busy(); }

    int cards_with_logo() const {
        int n = 0;
        for (auto* card : page().findChildren<PackageCard*>()) {
            if (card->isVisible() && card->tile() != nullptr && card->tile()->has_icon()) {
                ++n;
            }
        }
        return n;
    }

    int visible_cards() const {
        int n = 0;
        for (auto* card : page().findChildren<PackageCard*>()) {
            n += card->isVisible() ? 1 : 0;
        }
        return n;
    }
};

// The cards of a view that are on screen: inside their scroll area's viewport.
QVector<PackageCard*> on_screen(QWidget* view) {
    QVector<PackageCard*> out;
    for (auto* scroll : view->findChildren<QScrollArea*>()) {
        if (!scroll->isVisible()) {
            continue;
        }
        const QRect port = scroll->viewport()->rect();
        for (auto* card : scroll->widget()->findChildren<PackageCard*>()) {
            if (!card->isVisible()) {
                continue;
            }
            const QRect at(card->mapTo(scroll->viewport(), QPoint(0, 0)), card->size());
            if (port.intersects(at)) {
                out.push_back(card);
            }
        }
    }
    return out;
}

int with_logo(const QVector<PackageCard*>& cards) {
    return static_cast<int>(std::count_if(cards.begin(), cards.end(), [](PackageCard* c) {
        return c->tile() != nullptr && c->tile()->has_icon();
    }));
}

// LSW_LIVE_LOGOS=1: only the logos. For each view, the time until its page is shown, until the
// last on-screen card got its logo, and until the last card of the whole page got one (the
// network goes quiet for two seconds), cold or warm as the cache is.
int logos_only(const QString& cache) {
    auto web = std::make_shared<CountingFetcher>();
    AgentRpcClient rpc;
    const auto session = [&](const char* label) {
        auto service =
            std::make_unique<PackagesService>(rpc, QDir(cache).filePath(QStringLiteral("packs")),
                                              PackagesService::HostCatalog{cache, web});
        service->set_user_name(QStringLiteral("lsw"));
        bool loaded = false;
        service->load_catalog(false, [&](const auto&) { loaded = true; });
        wait_for([&] { return loaded; }, 300000);
        auto frame = std::make_unique<Frame>();
        frame_page(*frame, *service);
        frame->window.resize(1920, 1080);
        // Discover's picks ask for their logos first: let them finish.
        {
            QElapsedTimer quiet;
            quiet.start();
            wait_for(
                [&] {
                    if (web->in_flight() > 0) {
                        quiet.restart();
                    }
                    return quiet.elapsed() > 1500;
                },
                120000);
        }
        PackagesPage& page = *frame->page;
        PackagesBrowseView& browse = *page.browse();
        const auto measure = [&](const QString& name, const std::function<void()>& act) {
            web->reset();
            const QString before = browse.page().title;
            QElapsedTimer timer;
            timer.start();
            act();
            wait_for(
                [&] {
                    return !browse.busy() && browse.page().total > 0 &&
                           browse.page().title != before;
                },
                60000);
            const qint64 shown = timer.elapsed();
            qint64 last_screen = shown;
            qint64 last_any = shown;
            int screen_logos = -1;
            int any_logos = -1;
            QElapsedTimer quiet;
            quiet.start();
            while (timer.elapsed() < 120000) {
                QApplication::processEvents(QEventLoop::AllEvents, 10);
                const auto cards = on_screen(&browse);
                const int s = with_logo(cards);
                int a = 0;
                for (auto* card : browse.findChildren<PackageCard*>()) {
                    a += card->tile() != nullptr && card->tile()->has_icon() ? 1 : 0;
                }
                if (s != screen_logos) {
                    screen_logos = s;
                    last_screen = timer.elapsed();
                }
                if (a != any_logos) {
                    any_logos = a;
                    last_any = timer.elapsed();
                }
                if (web->in_flight() > 0) {
                    quiet.restart();
                } else if (quiet.elapsed() > 2000) {
                    break;
                }
            }
            const auto cards = on_screen(&browse);
            std::printf(
                "%-6s %-22s shown %5lld ms, on screen %2d/%2d logos by %5lld ms, page %2d/%2lld "
                "by %5lld ms: %s\n",
                label, qPrintable(name), shown, with_logo(cards), static_cast<int>(cards.size()),
                last_screen, any_logos,
                static_cast<long long>(browse.findChildren<PackageCard*>().size()), last_any,
                qPrintable(web->summary()));
            std::fflush(stdout);
        };
        measure(QStringLiteral("browse-first-view"), [&] { page.set_browsing(true); });
        measure(QStringLiteral("category-developer"),
                [&] { page.browse_to(QStringLiteral("developer")); });
        measure(QStringLiteral("category-games"), [&] { page.browse_to(QStringLiteral("games")); });
    };
    session("cold");
    session("warm");
    // The manifests gone (as after winget's index moved on), the logos kept.
    QDir(QDir(cache).filePath(QStringLiteral("winget/v1/packages"))).removeRecursively();
    session("nomani");
    // The logos' images gone too: only where they come from (sources.json) is left.
    QDir(QDir(cache).filePath(QStringLiteral("winget/v1/packages"))).removeRecursively();
    QDir logos(QDir(cache).filePath(QStringLiteral("logos/v1")));
    for (const QString& file :
         logos.entryList({QStringLiteral("*.img"), QStringLiteral("*.none")}, QDir::Files)) {
        logos.remove(file);
    }
    session("noimg ");
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    pkg_frame::Theme::apply();
    const QString cache = qEnvironmentVariable("LSW_LIVE_CACHE");
    if (cache.isEmpty()) {
        std::fprintf(stderr, "set LSW_LIVE_CACHE to a scratch folder\n");
        return 2;
    }
    if (qEnvironmentVariableIntValue("LSW_LIVE_LOGOS") == 1) {
        return logos_only(cache);
    }
    const QString shots = qEnvironmentVariable("LSW_LIVE_SHOTS");
    if (!shots.isEmpty()) {
        QDir().mkpath(shots);
    }
    auto web = std::make_shared<CountingFetcher>();
    AgentRpcClient rpc;
    auto service = std::make_unique<PackagesService>(
        rpc, QDir(cache).filePath(QStringLiteral("packs")),
        PackagesService::HostCatalog{cache, web});
    service->set_user_name(QStringLiteral("lsw"));
    auto frame = std::make_unique<Frame>();
    frame_page(*frame, *service);
    Run run{*frame, *web, shots};
    PackagesPage& page = run.page();
    PackagesBrowseView& browse = run.browse();

    // The picks ask for their logos once winget's index is read: wait for it, then the logos.
    run.step(QStringLiteral("discover-picks"), [] {}, [&] {
        return service->winget().state() ==
               lsw::host::services::winget::WingetCatalog::State::Ready;
    });
    std::printf("    picks with a logo: %d of %d\n", run.cards_with_logo(), run.visible_cards());

    run.step(
        QStringLiteral("browse-first-view"), [&] { page.set_browsing(true); },
        [&] { return run.browsed() && browse.page().total > 0; });
    std::printf("    %s: %d packages, %d cards, %d with a logo\n",
                qPrintable(browse.page().title), browse.page().total, run.visible_cards(),
                run.cards_with_logo());

    // Scrolled to the bottom: the cards further down ask for their logos only now.
    run.step(QStringLiteral("browse-scrolled"), [&] {
        for (auto* scroll : browse.findChildren<QScrollArea*>()) {
            scroll->verticalScrollBar()->setValue(scroll->verticalScrollBar()->maximum());
        }
    });
    std::printf("    with a logo now: %d\n", run.cards_with_logo());

    for (const auto& category : lsw::host::services::winget::Categories::all()) {
        run.step(
            QStringLiteral("category-%1").arg(category.key),
            [&] { page.browse_to(category.key); },
            [&] { return run.browsed() && browse.page().title == category.label; });
        QStringList first;
        for (int i = 0; i < std::min<int>(8, browse.page().rows.size()); ++i) {
            first << browse.page().rows[i].name;
        }
        std::printf("    %d packages; first: %s\n", browse.page().total,
                    qPrintable(first.join(QStringLiteral(" | "))));
    }

    page.browse_to(QStringLiteral("browsers"));
    wait_for([&] { return run.browsed(); }, 60000);
    run.idle();
    QStringList chips;
    for (auto* chip : browse.findChildren<QAbstractButton*>()) {
        if (chip->isVisible() && chip->isCheckable() && chip->property("letter").isNull() &&
            dynamic_cast<lsw::host::manager::CategoryChip*>(chip) != nullptr) {
            chips << chip->text();
        }
    }
    std::printf("    Browsers' tag chips: %s\n", qPrintable(chips.join(QStringLiteral(", "))));
    if (!chips.isEmpty()) {
        const QString tag = chips.front();
        run.step(
            QStringLiteral("tag-%1").arg(tag), [&] { browse.set_tag(tag); },
            [&] { return run.browsed() && browse.page().title.contains(tag); });
    }

    run.step(
        QStringLiteral("letters-F"),
        [&] {
            page.browse_to(QStringLiteral("letters"));
            browse.show_letters(QStringLiteral("F"));
        },
        [&] { return run.browsed() && browse.page().title == QStringLiteral("Starting with F"); });
    run.step(
        QStringLiteral("letters-hash"), [&] { browse.show_letters(QStringLiteral("#")); },
        [&] { return run.browsed() && browse.page().title == QStringLiteral("Starting with #"); });
    run.step(
        QStringLiteral("page-2"), [&] { browse.go_to_page(2); },
        [&] { return run.browsed() && browse.page().page == 2; });
    run.step(
        QStringLiteral("publishers"), [&] { page.browse_to(QStringLiteral("publishers")); },
        [&] { return run.browsed(); });
    run.step(
        QStringLiteral("publisher-Mozilla"),
        [&] { browse.show_publishers(QStringLiteral("Mozilla")); },
        [&] { return run.browsed() && browse.page().title == QStringLiteral("Mozilla"); });
    {
        QStringList names;
        for (const auto& row : browse.page().rows) {
            names << row.name;
        }
        std::printf("    Mozilla: %s\n", qPrintable(names.join(QStringLiteral(" | "))));
    }
    run.step(
        QStringLiteral("sort-publisher"),
        [&] { browse.set_sort(PackagesService::Sort::Publisher); },
        [&] { return run.browsed(); });
    run.step(
        QStringLiteral("sort-released"), [&] { browse.set_sort(PackagesService::Sort::Released); },
        [&] { return run.browsed(); });
    {
        QStringList dated;
        for (int i = 0; i < std::min<int>(6, browse.page().rows.size()); ++i) {
            dated << browse.page().rows[i].name + QLatin1Char(' ') +
                         browse.page().rows[i].release_date;
        }
        std::printf("    newest: %s; error: %s\n", qPrintable(dated.join(QStringLiteral(" | "))),
                    qPrintable(browse.error()));
    }
    run.step(
        QStringLiteral("sort-released-all"),
        [&] {
            page.browse_to(QStringLiteral("browsers"));
        },
        [&] { return run.browsed(); });
    std::printf("    released over a category: %s\n", qPrintable(browse.error()));
    run.step(
        QStringLiteral("sort-name"), [&] { browse.set_sort(PackagesService::Sort::Name); },
        [&] { return run.browsed(); });
    run.step(
        QStringLiteral("search-firefox"),
        [&] {
            page.browse_to(QStringLiteral("browsers"));
            page.search_field()->edit()->setText(QStringLiteral("firefox"));
        },
        [&] { return run.browsed() && browse.page().title.contains(QStringLiteral("firefox")); });
    {
        QStringList names;
        for (const auto& row : browse.page().rows) {
            names << row.name;
        }
        std::printf("    %s\n", qPrintable(names.join(QStringLiteral(" | "))));
    }
    page.search_field()->edit()->clear();

    run.step(
        QStringLiteral("details-firefox"),
        [&] { page.open_details(QStringLiteral("Mozilla.Firefox")); },
        [&] { return page.details()->details().has_value() && !page.details()->loading(); });
    if (const auto& d = page.details()->details()) {
        std::printf("    %s %s released %s, %lld versions, %lld builds, homepage %s\n",
                    qPrintable(d->name), qPrintable(d->version), qPrintable(d->release_date),
                    static_cast<long long>(d->versions.size()),
                    static_cast<long long>(d->builds.size()), qPrintable(d->homepage));
    }
    run.step(
        QStringLiteral("details-vlc"), [&] { page.open_details(QStringLiteral("VideoLAN.VLC")); },
        [&] { return page.details()->details().has_value() && !page.details()->loading(); });
    page.show_view(PackagesPage::View::Discover);

    run.step(QStringLiteral("logos-off"), [&] { service->set_third_party_logos(false); });
    std::printf("    with a logo: %d of %d\n", run.cards_with_logo(), run.visible_cards());
    run.step(QStringLiteral("logos-on"), [&] { service->set_third_party_logos(true); });
    std::printf("    with a logo: %d of %d\n", run.cards_with_logo(), run.visible_cards());

    bool refreshed = false;
    run.step(
        QStringLiteral("refresh"),
        [&] { service->load_catalog(true, [&](const auto&) { refreshed = true; }); },
        [&] { return refreshed; });

    // The queue's button at each width, with Windows off.
    page.set_browsing(false);
    service->add_to_queue({QStringLiteral("Mozilla.Firefox"), {}, {}});
    service->add_to_queue({QStringLiteral("VideoLAN.VLC"), {}, {}});
    service->add_to_queue({QStringLiteral("Mozilla.Firefox.de"), {}, {}});
    run.idle();
    const QSize minimum = frame->window.minimumSizeHint();
    std::printf("window minimum: %dx%d\n", minimum.width(), minimum.height());
    for (const QSize size : {QSize(minimum.width(), 620), QSize(1000, 620), QSize(1280, 800),
                             QSize(1600, 1000), QSize(1920, 1080)}) {
        frame->window.resize(size);
        settle(300);
        auto* go = page.install_button();
        std::printf("  %dx%d: install button %dx%d, text \"%s\", needs %d\n",
                    frame->window.width(), frame->window.height(), go->width(), go->height(),
                    qPrintable(go->text()), go->sizeHint().width());
        page.show_view(PackagesPage::View::Discover);
        page.set_browsing(false);
        run.snap(QStringLiteral("size-picks"));
        page.set_browsing(true);
        page.browse_to(QStringLiteral("browsers"));
        wait_for([&] { return run.browsed(); }, 60000);
        run.idle();
        run.snap(QStringLiteral("size-browse"));
        page.browse_to(QStringLiteral("publishers"));
        wait_for([&] { return run.browsed(); }, 60000);
        run.snap(QStringLiteral("size-publishers"));
        page.open_details(QStringLiteral("Mozilla.Firefox"));
        wait_for([&] { return page.details()->details().has_value(); }, 60000);
        run.idle();
        run.snap(QStringLiteral("size-details"));
        for (const auto view : {PackagesPage::View::Installed, PackagesPage::View::Activity,
                                PackagesPage::View::Packs}) {
            page.show_view(view);
            run.snap(QStringLiteral("size-view%1").arg(static_cast<int>(view)));
        }
        page.show_view(PackagesPage::View::Discover);
    }

    // A new session on the same cache: what the second first view costs.
    frame.reset();
    service.reset();
    auto again = std::make_unique<PackagesService>(
        rpc, QDir(cache).filePath(QStringLiteral("packs")),
        PackagesService::HostCatalog{cache, web});
    auto second = std::make_unique<Frame>();
    frame_page(*second, *again);
    Run cached{*second, *web, shots, run.shot};
    cached.step(
        QStringLiteral("cached-browse-first-view"), [&] { second->page->set_browsing(true); },
        [&] {
            return !second->page->browse()->busy() && second->page->browse()->page().total > 0;
        });
    std::printf("    with a logo: %d of %d\n", cached.cards_with_logo(), cached.visible_cards());

    // The MCP server's read-only pkg_* tools on the same service, Windows off.
    auto tools = lsw::host::mcp::PackageTool::all(*again);
    const auto call = [&tools](const std::string& name, const nlohmann::json& args) {
        for (auto& tool : tools) {
            if (tool->name() != name) {
                continue;
            }
            nlohmann::json result;
            bool done = false;
            QElapsedTimer timer;
            timer.start();
            std::thread caller([&] {
                result = tool->call(args);
                done = true;
            });
            while (!done && timer.elapsed() < 120000) {
                QApplication::processEvents(QEventLoop::AllEvents, 10);
            }
            caller.join();
            const std::string text =
                result.contains("content") ? result["content"][0].value("text", "") : "";
            std::printf("mcp %-15s %-60s %s in %lld ms: %s\n", name.c_str(),
                        args.dump().substr(0, 60).c_str(),
                        result.value("isError", true) ? "ERROR" : "ok", timer.elapsed(),
                        QString::fromStdString(text).simplified().left(150).toUtf8().constData());
            return;
        }
        std::printf("mcp %s: no such tool\n", name.c_str());
    };
    using J = nlohmann::json;
    call("pkg_catalog", J::object());
    call("pkg_categories", J::object());
    call("pkg_browse", {{"category", "browsers"}, {"count", 3}});
    call("pkg_browse", {{"publisher", "Mozilla"}, {"sort", "released"}, {"count", 3}});
    call("pkg_browse", {{"letter", "#"}, {"page", 2}, {"count", 3}});
    call("pkg_browse", {{"search", "vlc"}, {"count", 3}});
    call("pkg_browse", {{"category", "cooking"}});
    call("pkg_publishers", {{"filter", "moz"}});
    call("pkg_tags", {{"category", "browsers"}, {"count", 8}});
    call("pkg_tags", {{"category", "browsers"}, {"count", 8}, {"all_scripts", true}});
    call("pkg_search", {{"query", "firefox"}, {"all", true}, {"count", 5}});
    call("pkg_search", {{"query", "firefox"}});
    call("pkg_show", {{"id", "Mozilla.Firefox"}});
    call("pkg_show", {{"id", "Mozilla.Firefox.de"}, {"versions", true}});
    call("pkg_show", {{"id", "Not.APackage"}});
    call("pkg_logo", {{"id", "VideoLAN.VLC"}});
    call("pkg_logos", J::object());
    call("pkg_status", J::object());
    call("pkg_list", J::object());
    call("pkg_jobs", J::object());
    call("pkg_packs", J::object());
    return 0;
}
