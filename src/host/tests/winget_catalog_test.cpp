#include "fake_fetcher.hpp"
#include "lsw/host/platform/zip_extractor.hpp"
#include "lsw/host/services/winget/catalog.hpp"
#include "lsw/host/services/winget/categories.hpp"
#include "lsw/host/services/winget/index.hpp"
#include "lsw/host/services/winget/logos.hpp"

#include <QCryptographicHash>
#include <QDateTime>
#include "lsw/host/services/winget/manifest.hpp"
#include "lsw/host/services/winget/mszip.hpp"
#include "lsw/host/services/winget/yaml_lite.hpp"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QGuiApplication>
#include <QImage>
#include <QTemporaryDir>
#include <QThread>
#include <algorithm>
#include <cstdio>
#include <functional>
#include <memory>

using namespace lsw::host::services::winget;
using nlohmann::json;

namespace {

int g_failures = 0;

void check(bool ok, const char* label) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", label);
    if (!ok) {
        ++g_failures;
    }
}

QString fixture(const QString& name) {
    return QDir(QStringLiteral(LSW_WINGET_FIXTURES)).filePath(name);
}

QByteArray read(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray{};
}

bool wait_for(const std::function<bool()>& done, int timeout_ms = 10000) {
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

const QString kCdn = QStringLiteral("https://cdn.winget.microsoft.com/cache/");

void mszip_tests() {
    const auto small =
        mszip_decode(read(fixture(QStringLiteral("voidtools.Everything.versionData.mszyml"))));
    check(small && small->startsWith("sV: 1.0"), "a one-block versionData decodes");
    check(small && small->size() == 1607, "to the size its header names");
    const auto big =
        mszip_decode(read(fixture(QStringLiteral("JanDeDobbeleer.OhMyPosh.versionData.mszyml"))));
    check(big && big->size() == 121008, "a four-block versionData decodes, each block on the last");
    check(big && big->contains("v: 33.4.1") && big->endsWith("\n"), "to whole YAML");
    QByteArray broken = read(fixture(QStringLiteral("JanDeDobbeleer.OhMyPosh.versionData.mszyml")));
    broken[200] = static_cast<char>(broken[200] ^ 0x5a);
    check(!mszip_decode(broken), "a corrupt block is refused, not half-decoded");
    check(!mszip_decode(QByteArray("not mszip at all, twenty-four bytes plus")),
          "a wrong magic is refused");
    check(!mszip_decode(broken.left(100)), "a truncated file is refused");
}

void yaml_tests() {
    const QByteArray text = "# comment\r\n"
                            "Name: plain value # trailing comment\r\n"
                            "Quoted: \"a \\\"b\\\" \\u00e9\\x41\"\r\n"
                            "Single: 'it''s'\r\n"
                            "Folded: 'one\r\n"
                            "  two\r\n"
                            "\r\n"
                            "  three'\r\n"
                            "Plain: first line\r\n"
                            "  second line\r\n"
                            "Double: \"left\\nright\r\n"
                            "  joined\"\r\n"
                            "Literal: |\r\n"
                            "  keep\r\n"
                            "    indent\r\n"
                            "Fold: >-\r\n"
                            "  a\r\n"
                            "  b\r\n"
                            "Empty:\r\n"
                            "Null: ~\r\n"
                            "Flow: [x, 'y', \"z\"]\r\n"
                            "None: []\r\n"
                            "Map: {}\r\n"
                            "List:\r\n"
                            "- one\r\n"
                            "- key: v\r\n"
                            "  other: w\r\n"
                            "  nested:\r\n"
                            "  - deep\r\n"
                            "-\r\n"
                            "  k: late\r\n"
                            "Inner:\r\n"
                            "  Child: c\r\n"
                            "  'Quoted key': q\r\n"
                            "Url: https://example.org/a:b\r\n";
    QString error;
    const auto doc = parse_yaml(text, &error);
    check(doc.has_value(), "a YAML sample parses");
    if (!doc) {
        std::printf("     %s\n", qPrintable(error));
        return;
    }
    const json& d = *doc;
    check(d["Name"] == "plain value", "a plain value drops its comment");
    check(d["Quoted"] == "a \"b\" \xC3\xA9"
                         "A",
          "double quotes decode \\\", \\u and \\x");
    check(d["Single"] == "it's", "single quotes decode ''");
    check(d["Folded"] == "one two\nthree", "a quoted scalar folds lines and keeps an empty one");
    check(d["Plain"] == "first line second line", "a plain scalar folds its lines");
    check(d["Double"] == "left\nright joined", "a double-quoted scalar folds over lines");
    check(d["Literal"] == "keep\n  indent\n", "a literal block keeps its lines");
    check(d["Fold"] == "a b", "a folded block with - strips its end");
    check(d["Empty"].is_null() && d["Null"].is_null(), "empty and ~ are null");
    check(d["Flow"] == json::array({"x", "y", "z"}), "a flow sequence");
    check(d["None"] == json::array() && d["Map"] == json::object(), "empty flow collections");
    check(d["List"].size() == 3 && d["List"][0] == "one", "a sequence at the key's indent");
    check(d["List"][1]["other"] == "w" && d["List"][1]["nested"][0] == "deep",
          "a mapping in a sequence item, with a nested sequence");
    check(d["List"][2]["k"] == "late", "an item whose mapping starts on the next line");
    check(d["Inner"]["Child"] == "c" && d["Inner"]["Quoted key"] == "q", "nested and quoted keys");
    check(d["Url"] == "https://example.org/a:b", "a colon without a space is text");
    check(!parse_yaml("a: &anchor x\n"), "anchors are refused");
    check(!parse_yaml("a: \"never closed\n"), "an unclosed quote fails");
    check(!parse_yaml("a:\n  b: c\n d: e\n"), "a bad indentation fails");
}

void manifest_tests() {
    QString error;
    const auto vlc =
        Manifest::from_yaml(read(fixture(QStringLiteral("VideoLAN.VLC.manifest.yaml"))), &error);
    check(vlc.has_value(), "VLC's merged manifest parses");
    if (vlc) {
        const auto& d = vlc->details;
        check(d.id == QLatin1String("VideoLAN.VLC") && d.publisher == QLatin1String("VideoLAN"),
              "its id and publisher");
        check(d.description.startsWith(QLatin1String("VLC is a free and open source")) &&
                  d.description.contains(QLatin1String("\n\nSimple, fast and powerful")),
              "its multi-line double-quoted description keeps its \\n");
        check(!d.architectures.isEmpty() && !d.installer_type.isEmpty(), "its installers");
        check(d.origin == QLatin1String("index"), "details say they come from the index");
        check(vlc->logo_domain() == QLatin1String("videolan.org"), "its logo domain is its site");
    }
    const auto toys = Manifest::from_yaml(
        read(fixture(QStringLiteral("Microsoft.PowerToys.manifest.yaml"))), &error);
    check(toys.has_value(), "PowerToys' manifest parses");
    if (toys) {
        const auto& d = toys->details;
        check(d.description.contains(QLatin1String("productivity.\nInspired")),
              "a single-quoted description keeps its paragraph break");
        check(d.scopes.contains(QLatin1String("user")) &&
                  d.scopes.contains(QLatin1String("machine")),
              "scopes from every installer");
        check(d.architectures == QStringList({QStringLiteral("x64"), QStringLiteral("arm64")}),
              "architectures once each");
        check(d.installer_type == QLatin1String("burn"), "the root installer type");
        check(d.release_date == QLatin1String("2026-11-06"), "the release date");
        check(d.tags.contains(QLatin1String("fancyzones")), "tags");
        check(toys->icon_url.startsWith(QLatin1String("https://cdn.winget.microsoft.com/icons/")),
              "the manifest's own icon");
        check(toys->logo_domain().isEmpty(), "github.com stands for no package's logo");
    }
    const auto everything =
        Manifest::from_yaml(read(fixture(QStringLiteral("voidtools.Everything.manifest.yaml"))));
    check(everything && everything->details.publisher == QLatin1String("voidtools") &&
              everything->logo_domain() == QLatin1String("voidtools.com"),
          "Everything's manifest and logo domain");
    check(!Manifest::from_yaml("Name: no id\n"), "a manifest without PackageIdentifier is refused");
    const auto support_only = Manifest::from_yaml(
        "PackageIdentifier: Some.Tool\nPackageVersion: 1.0\nPackageName: Tool\nPublisher: Some\n"
        "PublisherSupportUrl: https://www.some-vendor.example/support\nManifestType: merged\n");
    check(support_only && support_only->logo_domain() == QLatin1String("some-vendor.example"),
          "with no PackageUrl or PublisherUrl, PublisherSupportUrl names the logo's site");
    const auto no_urls = Manifest::from_yaml(
        "PackageIdentifier: RazerInc.RazerInstaller.Synapse4\nPackageVersion: 4.0\n"
        "PackageName: Razer Synapse 4\nPublisher: Razer Inc.\nManifestType: merged\n");
    check(no_urls && no_urls->logo_domain().isEmpty(), "a manifest without any site names none");
    const auto installer_only = Manifest::from_yaml(
        "PackageIdentifier: Adobe.Acrobat.Reader.64-bit\nPackageVersion: 26.0\n"
        "PackageName: Reader\nPublisher: Adobe\nManifestType: merged\nInstallers:\n"
        "- Architecture: x64\n  InstallerType: exe\n"
        "  InstallerUrl: https://ardownload3.adobe.com/pub/adobe/AcroRdr.exe\n");
    check(installer_only && installer_only->logo_domain().isEmpty() &&
              installer_only->installer_domain() == QLatin1String("adobe.com"),
          "with no site at all, the installer's company domain stands in");
    const auto on_cdn = Manifest::from_yaml(
        "PackageIdentifier: A.B\nPackageVersion: 1\nPackageName: B\nPublisher: A\n"
        "ManifestType: merged\nInstallers:\n- Architecture: x64\n  InstallerType: exe\n"
        "  InstallerUrl: https://d1abc.cloudfront.net/b.exe\n- Architecture: x86\n"
        "  InstallerType: exe\n  InstallerUrl: https://github.com/a/b/releases/b.exe\n");
    check(on_cdn && on_cdn->installer_domain().isEmpty(),
          "a CDN or code host never stands for a package");
    const auto uk = Manifest::from_yaml(
        "PackageIdentifier: A.C\nPackageVersion: 1\nPackageName: C\nPublisher: A\n"
        "ManifestType: merged\nInstallers:\n- Architecture: x64\n  InstallerType: exe\n"
        "  InstallerUrl: https://download.example.co.uk/c.exe\n");
    check(uk && uk->installer_domain() == QLatin1String("example.co.uk"), "example.co.uk kept whole");

    const auto vd =
        mszip_decode(read(fixture(QStringLiteral("JanDeDobbeleer.OhMyPosh.versionData.mszyml"))));
    const auto versions = vd ? parse_version_data(*vd) : std::nullopt;
    check(versions && versions->size() > 100, "OhMyPosh's versionData lists its versions");
    check(versions && versions->front().version == QLatin1String("33.4.1") &&
              versions->front().path.startsWith(QLatin1String("manifests/j/JanDeDobbeleer/")) &&
              versions->front().sha256.size() == 64,
          "newest first, with path and SHA-256");
    check(logo_domain_of(QStringLiteral("https://www.mozilla.org/firefox/")) ==
              QLatin1String("mozilla.org"),
          "www. goes from a logo domain");
    check(logo_domain_of(QStringLiteral("https://gitlab.com/x/y")).isEmpty() &&
              logo_domain_of(QStringLiteral("ftp://example.org")).isEmpty(),
          "code hosts and other schemes give no logo domain");
}

void category_tests() {
    check(Categories::all().size() == 16, "sixteen categories");
    check(Categories::normalize_tag(QStringLiteral("  #Web_Browser ")) ==
              QLatin1String("web-browser"),
          "a tag folds case, #, spaces and underscores");
    check(Categories::normalize_tag(QStringLiteral("Large  Language--Model")) ==
              QLatin1String("large-language-model"),
          "repeated separators fold");
    const auto browsers = Categories::bit(Categories::find(QStringLiteral("browsers")));
    for (const char* tag : {"browser", "Web Browser", "webbrowser", "浏览器", "网页浏览器", "火狐",
                            "navegador", "браузер", "firefox", "chromium-browser"}) {
        if ((Categories::of_tag(QString::fromUtf8(tag)) & browsers) == 0) {
            std::printf("     %s is not a browser tag\n", tag);
            check(false, "every browser spelling maps to Browsers");
            return;
        }
    }
    check(true, "every browser spelling maps to Browsers");
    const auto ai = Categories::bit(Categories::find(QStringLiteral("AI")));
    check((Categories::of_tag(QStringLiteral("人工智能")) & ai) != 0 &&
              (Categories::of_tag(QStringLiteral("large_language_model")) & ai) != 0,
          "Chinese and English AI tags map to AI");
    const auto video = Categories::bit(Categories::find(QStringLiteral("video")));
    const auto audio = Categories::bit(Categories::find(QStringLiteral("audio")));
    check((Categories::of_tag(QStringLiteral("multimedia")) & video) != 0 &&
              (Categories::of_tag(QStringLiteral("multimedia")) & audio) != 0,
          "a tag can mean two categories");
    check((Categories::of_tag(QStringLiteral("video-converter")) & video) != 0,
          "a compound tag maps by its telling word");
    check(Categories::of_tag(QStringLiteral("windows")) == 0 &&
              Categories::of_tag(QStringLiteral("electron")) == 0,
          "words every package carries map nowhere");
    check(Categories::find(QStringLiteral("Office")) ==
                  Categories::find(QStringLiteral("office")) &&
              Categories::find(QStringLiteral("audio and music")) >= 0 &&
              Categories::find(QStringLiteral("nothing")) == -1,
          "categories are found by key, label or first word");
}

std::shared_ptr<const Index> fixture_index(QTemporaryDir& temp) {
    QString why;
    const QString out = temp.filePath(QStringLiteral("unpacked"));
    QFile::copy(fixture(QStringLiteral("source2.msix")), temp.filePath(QStringLiteral("s.msix")));
    check(lsw::host::platform::ZipExtractor::extract(temp.filePath(QStringLiteral("s.msix")), out,
                                                     why),
          "the fixture package unpacks");
    return Index::load(QDir(out).filePath(QStringLiteral("Public/index.db")), &why);
}

// Language and installer builds fold into the package they are builds of: one card, one search
// hit, its name without the build, the builds listed in order.
void build_tests(const Index& index) {
    check(Index::build_word(QStringLiteral("de")) && Index::build_word(QStringLiteral("en-US")) &&
              Index::build_word(QStringLiteral("ca-valencia")) &&
              Index::build_word(QStringLiteral("MSIX")) &&
              Index::build_word(QStringLiteral("64-bit")) &&
              Index::build_word(QStringLiteral("arm64")),
          "languages, installers and architectures are builds");
    check(!Index::build_word(QStringLiteral("Beta")) && !Index::build_word(QStringLiteral("EAP")) &&
              !Index::build_word(QStringLiteral("dev")) &&
              !Index::build_word(QStringLiteral("Nightly")),
          "channels and editions are not");
    const IndexEntry* firefox = index.find(QStringLiteral("Mozilla.Firefox"));
    check(firefox != nullptr && firefox->title == QLatin1String("Mozilla Firefox") &&
              firefox->build == QLatin1String("en-US"),
          "Mozilla Firefox (en-US) is Mozilla Firefox, build en-US");
    const IndexEntry* dev = index.find(QStringLiteral("Mozilla.Firefox.DeveloperEdition"));
    check(dev != nullptr && dev->title == QLatin1String("Firefox Developer Edition") &&
              dev->builds == 3 && !dev->variant,
          "Firefox Developer Edition heads its three other builds");
    if (dev != nullptr) {
        QStringList builds;
        for (const auto* member : index.family(*dev)) {
            builds << member->build;
        }
        check(builds == QStringList({QStringLiteral("en-US"), QStringLiteral("MSIX"),
                                     QStringLiteral("af"), QStringLiteral("de")}),
              "its family: itself, the installer, then the languages");
    }
    const IndexEntry* de = index.find(QStringLiteral("Mozilla.Firefox.DeveloperEdition.de"));
    check(de != nullptr && de->variant && de->base == QLatin1String("Mozilla.Firefox.DeveloperEdition") &&
              de->title == QLatin1String("Firefox Developer Edition") &&
              &index.head_of(*de) == dev && index.family(*de).size() == 4,
          "a language build knows its package");
    const IndexEntry* chrome = index.find(QStringLiteral("Google.Chrome"));
    check(chrome != nullptr && chrome->builds == 1 && chrome->build.isEmpty() &&
              chrome->title == QLatin1String("Google Chrome"),
          "Google Chrome heads its EXE build and keeps its name");
    const IndexEntry* reader = index.find(QStringLiteral("Adobe.Acrobat.Reader.64-bit"));
    check(reader != nullptr && !reader->variant && reader->builds == 0 &&
              reader->title == QLatin1String("Adobe Acrobat Reader") &&
              reader->build == QLatin1String("64-bit"),
          "a package alone in its family still drops the build from its name");
    const auto hits = index.search(QStringLiteral("developer edition"), false, 20);
    const auto ids = [&hits] {
        QStringList out;
        for (const auto& hit : hits) {
            out << hit.entry->id;
        }
        return out;
    }();
    check(ids.count(QStringLiteral("Mozilla.Firefox.DeveloperEdition")) == 1 &&
              std::none_of(hits.begin(), hits.end(), [](const Index::Hit& h) {
                  return h.entry->variant;
              }),
          "search lists the package once, its builds folded into it");
    const auto exact =
        index.search(QStringLiteral("Mozilla.Firefox.DeveloperEdition.de"), false, 5);
    check(!exact.isEmpty() &&
              exact.front().entry->id == QLatin1String("Mozilla.Firefox.DeveloperEdition.de"),
          "a build's own id still finds the build");
    check(index.search(QStringLiteral("Mozilla Firefox"), true, 5).size() == 1,
          "the name without its build matches exactly");
}

// Tags: spellings that differ by dashes are one tag; a tag in another script is kept for
// search and categories but not shown in English.
void tag_tests(const Index& index) {
    const QLocale english(QLocale::English, QLocale::UnitedStates);
    check(Categories::readable_in(QStringLiteral("web-browser"), english) &&
              Categories::readable_in(QStringLiteral("nettleser"), english) &&
              Categories::readable_in(QStringLiteral("c++"), english) &&
              Categories::readable_in(QStringLiteral("café"), english),
          "Latin tags read in English");
    check(!Categories::readable_in(QStringLiteral("浏览器"), english) &&
              !Categories::readable_in(QStringLiteral("браузер"), english),
          "Chinese and Cyrillic ones do not");
    check(Categories::readable_in(QStringLiteral("浏览器"),
                                  QLocale(QLocale::Chinese, QLocale::China)) &&
              Categories::readable_in(QStringLiteral("браузер"), QLocale(QLocale::Russian)),
          "but do in their own language");
    Index::Filter browsers;
    browsers.category = Categories::find(QStringLiteral("browsers"));
    const auto tags = index.top_tags(browsers, 0);
    const auto has = [&tags](const char* name) {
        return std::any_of(tags.begin(), tags.end(), [name](const Index::Count& c) {
            return c.name == QLatin1String(name);
        });
    };
    check(has("web-browser") != has("webbrowser"),
          "web-browser and webbrowser are one chip");
    Index::Filter dashed = browsers;
    dashed.tag = QStringLiteral("webbrowser");
    Index::Filter plain = browsers;
    plain.tag = QStringLiteral("web-browser");
    check(index.filter(dashed).size() == index.filter(plain).size() &&
              !index.filter(plain).isEmpty(),
          "either spelling lists the packages of both");
    Index::Filter chinese = browsers;
    chinese.tag = QStringLiteral("浏览器");
    check(!index.filter(chinese).isEmpty(), "a tag in another script still narrows");
}

void index_tests() {
    QTemporaryDir temp;
    const auto index = fixture_index(temp);
    check(index != nullptr, "the fixture index loads");
    if (!index) {
        return;
    }
    check(index->size() == 49, "with its 49 packages");
    const IndexEntry* firefox = index->find(QStringLiteral("mozilla.firefox"));
    check(firefox != nullptr && firefox->name == QLatin1String("Mozilla Firefox (en-US)") &&
              firefox->publisher == QLatin1String("Mozilla") && firefox->hash8.size() == 8,
          "a package by id in any case, with publisher and hash");
    const IndexEntry* af = index->find(QStringLiteral("Mozilla.Firefox.DeveloperEdition.af"));
    const IndexEntry* exe = index->find(QStringLiteral("Google.Chrome.EXE"));
    const IndexEntry* beta = index->find(QStringLiteral("Google.Chrome.Beta"));
    check(af != nullptr && af->variant && exe != nullptr && exe->variant,
          "language and packaging builds are variants");
    check(beta != nullptr && !beta->variant && firefox != nullptr && !firefox->variant,
          "a beta and the base package are not");
    const int browsers = Categories::find(QStringLiteral("browsers"));
    check(firefox != nullptr && (firefox->categories & Categories::bit(browsers)) != 0,
          "Firefox sits in Browsers");
    Index::Filter in_browsers;
    in_browsers.category = browsers;
    const auto listed = index->filter(in_browsers);
    const bool no_variants =
        std::none_of(listed.begin(), listed.end(), [](const IndexEntry* e) { return e->variant; });
    check(!listed.isEmpty() && no_variants, "Browse leaves variants out");
    check(index->category_counts()[browsers] == listed.size(), "the chip counts what it lists");
    in_browsers.variants = true;
    check(index->filter(in_browsers).size() > listed.size(), "variants show when asked");
    const auto hits = index->search(QStringLiteral("firefox"), false, 10);
    check(!hits.isEmpty() && hits.front().entry->id == QLatin1String("Mozilla.Firefox"),
          "search puts Firefox itself first");
    const auto vlc = index->search(QStringLiteral("vlc"), false, 5);
    check(!vlc.isEmpty() && vlc.front().entry->id == QLatin1String("VideoLAN.VLC"),
          "a moniker or id part finds VLC");
    const auto exact = index->search(QStringLiteral("7zip.7zip"), true, 5);
    check(exact.size() == 1 && exact.front().match == QLatin1String("id"), "exact search by id");
    check(index->search(QStringLiteral("zzzzqqq"), false, 5).isEmpty(), "nothing for nonsense");
    Index::Filter by_publisher;
    by_publisher.publisher = QStringLiteral("mozilla");
    check(index->filter(by_publisher).size() == 3, "a publisher's packages, variants left out");
    Index::Filter by_letter;
    by_letter.letter = QStringLiteral("#");
    const auto digits = index->filter(by_letter);
    check(!digits.isEmpty() && digits.front()->id == QLatin1String("7zip.7zip"),
          "# lists names that start with a digit");
    const auto publishers = index->publishers();
    check(!publishers.isEmpty() && publishers.front().name == QLatin1String("Microsoft"),
          "publishers, most packages first");
    check(index->publisher_named(QStringLiteral("MOZILLA")) == QLatin1String("Mozilla"),
          "a publisher in any case");
    Index::Filter tagged = {};
    tagged.category = browsers;
    const auto tags = index->top_tags(tagged, 5);
    check(!tags.isEmpty() && tags.front().count >= tags.back().count,
          "a category's tags, most first");
    tagged.tag = tags.isEmpty() ? QString{} : tags.front().name;
    check(!index->filter(tagged).isEmpty(), "a tag narrows the category");
    build_tests(*index);
    tag_tests(*index);
    QFile bad(temp.filePath(QStringLiteral("bad.db")));
    check(bad.open(QIODevice::WriteOnly), "a scratch file opens");
    bad.write("this is not sqlite");
    bad.close();
    QString why;
    check(!Index::load(temp.filePath(QStringLiteral("bad.db")), &why) && !why.isEmpty(),
          "a file that is not an index is refused with a reason");

    // LSW_WINGET_REAL_DB=<index.db> reports on the whole real index (no check depends on it).
    const QByteArray real = qgetenv("LSW_WINGET_REAL_DB");
    if (real.isEmpty()) {
        return;
    }
    QElapsedTimer timer;
    timer.start();
    const auto whole = Index::load(QString::fromLocal8Bit(real), &why);
    if (!whole) {
        std::printf("     the real index does not load: %s\n", qPrintable(why));
        return;
    }
    std::printf("     real index: %d packages in %lld ms\n", whole->size(), timer.elapsed());
    const auto counts = whole->category_counts();
    int none = 0;
    int variants = 0;
    for (const auto& entry : whole->entries()) {
        none += (entry.categories == 0 && !entry.variant) ? 1 : 0;
        variants += entry.variant ? 1 : 0;
    }
    for (int i = 0; i < counts.size(); ++i) {
        std::printf("     %-24s %d\n", qPrintable(Categories::all()[i].label), counts[i]);
    }
    std::printf("     in no category: %d, variants: %d\n", none, variants);
    // LSW_WINGET_FAMILIES=1 lists every family of builds, to read the grouping by eye.
    if (!qEnvironmentVariableIsEmpty("LSW_WINGET_FAMILIES")) {
        for (const auto& entry : whole->entries()) {
            if (entry.builds == 0) {
                continue;
            }
            QStringList builds;
            for (const auto* member : whole->family(entry)) {
                builds << member->build;
            }
            std::printf("     family %s \"%s\" [%s]\n", qPrintable(entry.id),
                        qPrintable(entry.title), qPrintable(builds.join(QLatin1Char(' '))));
        }
    }
    timer.restart();
    const auto found = whole->search(QStringLiteral("firefox"), false, 5);
    std::printf("     search firefox in %lld ms:", timer.elapsed());
    for (const auto& hit : found) {
        std::printf(" %s", qPrintable(hit.entry->id));
    }
    std::printf("\n");
}

struct Cdn {
    FakeFetcher* fetcher = nullptr;
    QString hash_everything;
    QString manifest_path;
};

void serve_everything(FakeFetcher& fetcher, const Index& index) {
    const IndexEntry* entry = index.find(QStringLiteral("voidtools.Everything"));
    fetcher.answer_file(
        kCdn +
            QStringLiteral("packages/voidtools.Everything/%1/versionData.mszyml").arg(entry->hash8),
        fixture(QStringLiteral("voidtools.Everything.versionData.mszyml")));
    const auto vd =
        mszip_decode(read(fixture(QStringLiteral("voidtools.Everything.versionData.mszyml"))));
    const auto versions = parse_version_data(*vd);
    fetcher.answer_file(kCdn + versions->front().path,
                        fixture(QStringLiteral("voidtools.Everything.manifest.yaml")));
}

void catalog_tests() {
    QTemporaryDir cache;
    auto fetcher = std::make_shared<FakeFetcher>();
    WebFetcher::Response msix;
    msix.status = 200;
    msix.body = read(fixture(QStringLiteral("source2.msix")));
    msix.headers.insert("etag", "\"0x1\"");
    msix.headers.insert("last-modified", "Tue, 01 Dec 2026 15:59:56 GMT");
    fetcher->answer(kCdn + QStringLiteral("source2.msix"), msix);

    {
        WingetCatalog catalog(cache.path(), fetcher);
        bool done = false;
        catalog.ensure([&] { done = true; });
        check(wait_for([&] { return done; }), "the first ensure finishes");
        check(catalog.state() == WingetCatalog::State::Ready && catalog.index() &&
                  catalog.index()->size() == 49,
              "it fetched and read the index");
        check(QFile::exists(QDir(catalog.dir()).filePath(QStringLiteral("index.db"))) &&
                  QFile::exists(QDir(catalog.dir()).filePath(QStringLiteral("source.json"))),
              "and kept it in the versioned cache");
        check(catalog.dir().endsWith(QLatin1String("winget/v1")), "under winget/v1");

        serve_everything(*fetcher, *catalog.index());
        std::optional<WingetCatalog::Result<Manifest>> got;
        catalog.manifest(QStringLiteral("voidtools.everything"), {},
                         [&](const auto& r) { got = r; });
        check(wait_for([&] { return got.has_value(); }), "a manifest arrives");
        check(got && got->value && got->value->details.name == QLatin1String("Everything"),
              "Everything's manifest, checked against its SHA-256");
        fetcher->clear_asked();
        got.reset();
        catalog.manifest(QStringLiteral("voidtools.Everything"), {},
                         [&](const auto& r) { got = r; });
        wait_for([&] { return got.has_value(); });
        check(got && got->value && fetcher->asked().isEmpty(), "asked again, it costs no request");
        check(catalog.known_manifest(QStringLiteral("VOIDTOOLS.EVERYTHING")) != nullptr,
              "the session remembers it");
    }

    {
        // A refresh with no network in a new session keeps the copy on disk.
        auto offline = std::make_shared<FakeFetcher>();
        WingetCatalog catalog(cache.path(), offline);
        catalog.set_wait_for_refresh(true);
        bool done = false;
        catalog.refresh([&] { done = true; });
        wait_for([&] { return done; });
        check(catalog.state() == WingetCatalog::State::Ready && catalog.index() != nullptr &&
                  catalog.index()->size() == 49 && offline->count("source2.msix") == 1,
              "a refresh that cannot reach the CDN keeps the cached index");
        check(!catalog.error().isEmpty(), "and says the refresh failed");
    }

    {
        // A new session reads the cache: no network at all while the index is fresh.
        fetcher->clear_asked();
        WingetCatalog catalog(cache.path(), fetcher);
        bool done = false;
        catalog.ensure([&] { done = true; });
        wait_for([&] { return done; });
        check(catalog.state() == WingetCatalog::State::Ready && fetcher->asked().isEmpty(),
              "a fresh cached index loads without the network");
        std::optional<WingetCatalog::Result<Manifest>> got;
        catalog.manifest(QStringLiteral("voidtools.Everything"), {},
                         [&](const auto& r) { got = r; });
        wait_for([&] { return got.has_value(); });
        check(got && got->value && fetcher->asked().isEmpty(),
              "and so does a manifest it fetched before");
        std::optional<WingetCatalog::Result<QVector<VersionRef>>> versions;
        catalog.versions(QStringLiteral("voidtools.Everything"),
                         [&](const auto& r) { versions = r; });
        wait_for([&] { return versions.has_value(); });
        check(versions && versions->value && versions->value->size() > 1, "and its versions");
    }

    {
        // A day old: asked again with its ETag and date; 304 keeps it.
        fetcher->clear_asked();
        WebFetcher::Response same;
        same.status = 304;
        fetcher->answer(kCdn + QStringLiteral("source2.msix"), same);
        WingetCatalog catalog(cache.path(), fetcher);
        catalog.set_max_age(std::chrono::seconds(-1));
        bool done = false;
        catalog.ensure([&] { done = true; });
        wait_for([&] { return done; });
        check(wait_for([&] { return fetcher->count(QStringLiteral("source2.msix")) == 1; }),
              "a stale index is asked for again");
        check(!fetcher->asked().isEmpty() &&
                  fetcher->asked().front().headers.value("If-None-Match") == "\"0x1\"" &&
                  fetcher->asked().front().headers.value("If-Modified-Since").startsWith("Tue"),
              "with If-None-Match and If-Modified-Since");
        QCoreApplication::processEvents();
        check(catalog.state() == WingetCatalog::State::Ready && catalog.index(),
              "an unchanged index stays");
    }

    {
        // A corrupt index on disk is fetched again.
        QFile db(
            QDir(cache.filePath(QStringLiteral("winget/v1"))).filePath(QStringLiteral("index.db")));
        check(db.open(QIODevice::WriteOnly | QIODevice::Truncate), "the cached index opens");
        db.write("garbage");
        db.close();
        fetcher->answer(kCdn + QStringLiteral("source2.msix"), msix);
        fetcher->clear_asked();
        WingetCatalog catalog(cache.path(), fetcher);
        bool done = false;
        catalog.ensure([&] { done = true; });
        wait_for([&] { return done; });
        check(catalog.state() == WingetCatalog::State::Ready &&
                  fetcher->count(QStringLiteral("source2.msix")) == 1,
              "a corrupt cached index is fetched again");
    }

    {
        // Offline with no cache: Failed, with a reason, and no hang.
        QTemporaryDir empty;
        auto offline = std::make_shared<FakeFetcher>();
        WingetCatalog catalog(empty.path(), offline);
        bool done = false;
        catalog.ensure([&] { done = true; });
        check(wait_for([&] { return done; }), "offline, ensure still finishes");
        check(catalog.state() == WingetCatalog::State::Failed && !catalog.error().isEmpty(),
              "Failed, with why");
        offline->clear_asked();
        done = false;
        catalog.ensure([&] { done = true; });
        wait_for([&] { return done; });
        check(offline->asked().isEmpty(), "and it does not ask again at once");
    }

    {
        // A manifest whose bytes do not match the index's SHA-256 is refused.
        QTemporaryDir other;
        auto liar = std::make_shared<FakeFetcher>();
        liar->answer(kCdn + QStringLiteral("source2.msix"), msix);
        WingetCatalog catalog(other.path(), liar);
        bool done = false;
        catalog.ensure([&] { done = true; });
        wait_for([&] { return done; });
        serve_everything(*liar, *catalog.index());
        const auto vd =
            mszip_decode(read(fixture(QStringLiteral("voidtools.Everything.versionData.mszyml"))));
        WebFetcher::Response tampered;
        tampered.status = 200;
        tampered.body =
            read(fixture(QStringLiteral("voidtools.Everything.manifest.yaml"))) + "# x\r\n";
        liar->answer(kCdn + parse_version_data(*vd)->front().path, tampered);
        std::optional<WingetCatalog::Result<Manifest>> got;
        catalog.manifest(QStringLiteral("voidtools.Everything"), {},
                         [&](const auto& r) { got = r; });
        wait_for([&] { return got.has_value(); });
        check(got && !got->value && got->error.contains(QLatin1String("SHA-256")),
              "a tampered manifest is refused");
        got.reset();
        catalog.manifest(QStringLiteral("Nobody.Nothing"), {}, [&](const auto& r) { got = r; });
        wait_for([&] { return got.has_value(); });
        check(got && !got->value, "an id the index lacks is refused");
    }
}

QByteArray png() {
    QImage image(8, 8, QImage::Format_ARGB32);
    image.fill(Qt::red);
    QByteArray out;
    QBuffer buffer(&out);
    buffer.open(QIODevice::WriteOnly);
    image.save(&buffer, "PNG");
    return out;
}

void logo_tests() {
    QTemporaryDir cache;
    auto fetcher = std::make_shared<FakeFetcher>();
    PackageLogos logos(cache.path(), fetcher);
    WebFetcher::Response image;
    image.status = 200;
    image.body = png();
    fetcher->answer(PackageLogos::favicon_url(QStringLiteral("videolan.org")), image);
    std::optional<QByteArray> got;
    logos.fetch({}, QStringLiteral("videolan.org"), [&](const QByteArray& d) { got = d; });
    wait_for([&] { return got.has_value(); });
    check(got && !got->isEmpty(), "a site icon from the favicon service");
    check(PackageLogos::favicon_url(QStringLiteral("videolan.org")) ==
              QLatin1String("https://www.google.com/s2/favicons?domain=videolan.org&sz=64"),
          "asked at sz=64");
    fetcher->clear_asked();
    got.reset();
    logos.fetch({}, QStringLiteral("videolan.org"), [&](const QByteArray& d) { got = d; });
    wait_for([&] { return got.has_value(); });
    check(got && !got->isEmpty() && fetcher->asked().isEmpty(), "then from the disk cache");

    WebFetcher::Response missing;
    missing.status = 404;
    fetcher->answer(PackageLogos::favicon_url(QStringLiteral("nowhere.example")), missing);
    fetcher->answer(PackageLogos::favicon_url(QStringLiteral("www.nowhere.example")), missing);
    fetcher->answer(QStringLiteral("https://nowhere.example/favicon.ico"), missing);
    got.reset();
    logos.fetch({}, QStringLiteral("nowhere.example"), [&](const QByteArray& d) { got = d; });
    wait_for([&] { return got.has_value(); });
    fetcher->clear_asked();
    got.reset();
    logos.fetch({}, QStringLiteral("nowhere.example"), [&](const QByteArray& d) { got = d; });
    wait_for([&] { return got.has_value(); });
    check(got && got->isEmpty() && fetcher->asked().isEmpty(),
          "a site without an icon is remembered");

    // A 404 the favicon service gives while busy: asked once more a moment later.
    const QString busy = PackageLogos::favicon_url(QStringLiteral("epicgames.com"));
    fetcher->answer(busy, missing);
    fetcher->clear_asked();
    got.reset();
    logos.fetch({}, QStringLiteral("epicgames.com"), [&](const QByteArray& d) { got = d; });
    check(wait_for([&] { return fetcher->count(QStringLiteral("epicgames.com")) == 1; }),
          "a busy site icon is asked");
    fetcher->answer(busy, image);
    wait_for([&] { return got.has_value(); });
    check(got && !got->isEmpty() && fetcher->count(QStringLiteral("epicgames.com")) == 2,
          "a 404 is asked once more before it is believed");

    // A 404 is believed for hours, not a week: an older one (as earlier versions wrote it,
    // several statuses run together) is asked again.
    const QString key_file = QDir(logos.dir()).filePath(
        QString::fromLatin1(QCryptographicHash::hash("site:nowhere.example",
                                                     QCryptographicHash::Sha1)
                                .toHex()) +
        QStringLiteral(".none"));
    {
        QFile none(key_file);
        check(none.open(QIODevice::WriteOnly | QIODevice::Truncate), "the 404 file is there");
        none.write("2 404");
        none.flush();
        none.setFileTime(QDateTime::currentDateTime().addSecs(-7 * 3600),
                         QFileDevice::FileModificationTime);
    }
    fetcher->answer(PackageLogos::favicon_url(QStringLiteral("nowhere.example")), image);
    fetcher->clear_asked();
    got.reset();
    logos.fetch({}, QStringLiteral("nowhere.example"), [&](const QByteArray& d) { got = d; });
    wait_for([&] { return got.has_value(); });
    check(got && !got->isEmpty(), "a 404 older than six hours is asked again");

    // Known to the favicon service only by its www name.
    fetcher->answer(PackageLogos::favicon_url(QStringLiteral("gigabyte.com")), missing);
    fetcher->answer(PackageLogos::favicon_url(QStringLiteral("www.gigabyte.com")), image);
    got.reset();
    logos.fetch({}, QStringLiteral("gigabyte.com"), [&](const QByteArray& d) { got = d; });
    wait_for([&] { return got.has_value(); });
    check(got && !got->isEmpty(), "a site the favicon service knows only as www. still shows");

    // The favicon service has nothing either way: the site's own favicon.ico.
    fetcher->answer(PackageLogos::favicon_url(QStringLiteral("epicgames.com")), missing);
    fetcher->answer(PackageLogos::favicon_url(QStringLiteral("www.epicgames.com")), missing);
    fetcher->answer(QStringLiteral("https://epicgames.com/favicon.ico"), image);
    QFile::remove(QDir(logos.dir()).filePath(
        QString::fromLatin1(
            QCryptographicHash::hash("site:epicgames.com", QCryptographicHash::Sha1).toHex()) +
        QStringLiteral(".img")));
    got.reset();
    logos.fetch({}, QStringLiteral("epicgames.com"), [&](const QByteArray& d) { got = d; });
    wait_for([&] { return got.has_value(); });
    check(got && !got->isEmpty(), "the site's own favicon.ico when the service has none");
    logos.set_third_party(false);
    fetcher->clear_asked();
    got.reset();
    logos.fetch({}, QStringLiteral("unseen.example"), [&](const QByteArray& d) { got = d; });
    wait_for([&] { return got.has_value(); });
    check(got && got->isEmpty() && fetcher->asked().isEmpty(),
          "with site icons off, neither Google nor the site is asked");
    logos.set_third_party(true);

    // A Microsoft Store app: the Store's catalog names its logo.
    const QByteArray catalog_json = R"({"Products":[{"LocalizedProperties":[{"Images":[
        {"ImagePurpose":"Tile","Width":150,"Height":150,"Uri":"//store-images.s-microsoft.com/t150"},
        {"ImagePurpose":"Logo","Width":50,"Height":50,"Uri":"//store-images.s-microsoft.com/l50"},
        {"ImagePurpose":"Logo","Width":100,"Height":100,"Uri":"//store-images.s-microsoft.com/l100"},
        {"ImagePurpose":"Logo","Width":75,"Height":75,"Uri":"//store-images.s-microsoft.com/l75"},
        {"ImagePurpose":"Screenshot","Width":64,"Height":64,"Uri":"//x/shot"}]}]}]})";
    check(PackageLogos::store_logo_url(catalog_json) ==
              QLatin1String("https://store-images.s-microsoft.com/l75"),
          "the Store's smallest Logo at least 64 wide, as https");
    check(PackageLogos::store_logo_url("{}").isEmpty() &&
              PackageLogos::store_logo_url("not json").isEmpty(),
          "an answer without products names none");
    WebFetcher::Response listing;
    listing.status = 200;
    listing.body = catalog_json;
    fetcher->answer(PackageLogos::store_catalog_url(QStringLiteral("9NKSQGP7F2NH")), listing);
    fetcher->answer(QStringLiteral("https://store-images.s-microsoft.com/l75"), image);
    got.reset();
    logos.store(QStringLiteral("9NKSQGP7F2NH"), [&](const QByteArray& d) { got = d; });
    wait_for([&] { return got.has_value(); });
    check(got && !got->isEmpty(), "a Store app's logo from the Store's catalog");

    // winget's icon extraction gave MSI Center OneDrive's icon: shared across publishers, it
    // stands for neither.
    const QString onedrive_icon = QStringLiteral("https://cdn.winget.microsoft.com/icons/b9be.ico");
    logos.remember(QStringLiteral("Microsoft.OneDrive"), {onedrive_icon, {}, QStringLiteral("1")});
    logos.remember(QStringLiteral("Microsoft.OneDrive.Beta"), {onedrive_icon, {}, QStringLiteral("1")});
    check(!logos.icon_shared(QStringLiteral("Microsoft.OneDrive"), onedrive_icon),
          "an icon one publisher's packages share is theirs");
    logos.remember(QStringLiteral("MSI.MSICenter"), {onedrive_icon, QStringLiteral("msi.com"),
                                                     QStringLiteral("1")});
    check(logos.icon_shared(QStringLiteral("MSI.MSICenter"), onedrive_icon) &&
              logos.icon_shared(QStringLiteral("Microsoft.OneDrive"), onedrive_icon),
          "one icon named by two publishers' packages stands for neither");
    fetcher->clear_asked();
    got.reset();
    logos.store(QStringLiteral("9NKSQGP7F2NH"), [&](const QByteArray& d) { got = d; });
    wait_for([&] { return got.has_value(); });
    check(got && !got->isEmpty() && fetcher->asked().isEmpty(), "then from the disk cache");

    // A .none an earlier version wrote (a bare status) is not believed: asked again.
    const QString old_none = QDir(logos.dir()).filePath(
        QString::fromLatin1(
            QCryptographicHash::hash("site:old.example", QCryptographicHash::Sha1).toHex()) +
        QStringLiteral(".none"));
    {
        QFile none(old_none);
        check(none.open(QIODevice::WriteOnly | QIODevice::Truncate), "an old .none file");
        none.write("404");
    }
    fetcher->answer(PackageLogos::favicon_url(QStringLiteral("old.example")), image);
    got.reset();
    logos.fetch({}, QStringLiteral("old.example"), [&](const QByteArray& d) { got = d; });
    wait_for([&] { return got.has_value(); });
    check(got && !got->isEmpty(), "a fresh 404 an earlier version remembered is asked again");

    logos.set_third_party(false);
    fetcher->clear_asked();
    got.reset();
    logos.fetch({}, QStringLiteral("example.org"), [&](const QByteArray& d) { got = d; });
    wait_for([&] { return got.has_value(); });
    check(got && got->isEmpty() && fetcher->asked().isEmpty(),
          "with third-party logos off, Google is never asked");
    const QString icon = QStringLiteral("https://cdn.winget.microsoft.com/icons/abc.png");
    fetcher->answer(icon, image);
    got.reset();
    logos.fetch(icon, QStringLiteral("example.org"), [&](const QByteArray& d) { got = d; });
    wait_for([&] { return got.has_value(); });
    check(got && !got->isEmpty() && fetcher->count(QStringLiteral("google")) == 0,
          "but the manifest's own icon on winget's CDN still shows");
    QFile::remove(QDir(logos.dir()).filePath(QStringLiteral("x.img")));
    // A cached file that is not an image is dropped and fetched again.
    for (const QString& name : QDir(logos.dir()).entryList({QStringLiteral("*.img")})) {
        QFile f(QDir(logos.dir()).filePath(name));
        check(f.open(QIODevice::WriteOnly | QIODevice::Truncate), "a cached logo opens");
        f.write("not an image");
    }
    logos.set_third_party(true);
    fetcher->clear_asked();
    got.reset();
    logos.fetch({}, QStringLiteral("videolan.org"), [&](const QByteArray& d) { got = d; });
    wait_for([&] { return got.has_value(); });
    check(got && !got->isEmpty() && fetcher->count(QStringLiteral("videolan")) == 1,
          "a corrupt cached logo is fetched again");
}

void logo_source_tests() {
    QTemporaryDir cache;
    auto fetcher = std::make_shared<FakeFetcher>();
    const QString icon = QStringLiteral("https://cdn.winget.microsoft.com/icons/vlc.png");
    {
        PackageLogos logos(cache.path(), fetcher);
        check(!logos.source_of(QStringLiteral("VideoLAN.VLC")), "no source known at first");
        logos.remember(QStringLiteral("VideoLAN.VLC"),
                       {icon, QStringLiteral("videolan.org"), QStringLiteral("0a1b2c3d")});
        logos.remember(QStringLiteral("No.Logo"), {{}, {}, QStringLiteral("11112222")});
        const auto known = logos.source_of(QStringLiteral("videolan.vlc"));
        check(known && known->icon_url == icon && known->domain == QLatin1String("videolan.org"),
              "a remembered source is known, whatever the id's case");
    }
    {
        PackageLogos logos(cache.path(), fetcher);
        const auto vlc = logos.source_of(QStringLiteral("VideoLAN.VLC"));
        check(vlc && vlc->icon_url == icon && vlc->domain == QLatin1String("videolan.org") &&
                  vlc->revision == QLatin1String("0a1b2c3d"),
              "a later session reads it from sources.json");
        const auto none = logos.source_of(QStringLiteral("No.Logo"));
        check(none && none->icon_url.isEmpty() && none->domain.isEmpty(),
              "and that a package has no logo source");
    }
    const QString file = QDir(cache.path()).filePath(QStringLiteral("logos/v1/sources.json"));
    for (const QByteArray& bad :
         {QByteArray("{\"version\":1,\"packages\":{\"a\":"), QByteArray("[1,2,3]"),
          QByteArray("{\"version\":99,\"packages\":{\"videolan.vlc\":{\"icon\":\"x\"}}}"),
          QByteArray("{\"version\":1,\"packages\":{\"videolan.vlc\":{\"icon\":"
                     "\"file:///etc/passwd\"},\"b\":5,\"c\":{\"site\":7}}}")}) {
        QFile f(file);
        f.open(QIODevice::WriteOnly | QIODevice::Truncate);
        f.write(bad);
        f.close();
        PackageLogos logos(cache.path(), fetcher);
        check(!logos.source_of(QStringLiteral("VideoLAN.VLC")),
              "a cut, foreign or unsafe sources.json is ignored");
        const auto c = logos.source_of(QStringLiteral("c"));
        check(!c || (c->icon_url.isEmpty() && c->domain.isEmpty()),
              "a field of the wrong type reads as empty");
        logos.remember(QStringLiteral("Fresh.One"), {icon, {}, QStringLiteral("1")});
    }
    PackageLogos logos(cache.path(), fetcher);
    check(logos.source_of(QStringLiteral("Fresh.One")).has_value(),
          "and is written anew by the next source");
}

}  // namespace

int main(int argc, char** argv) {
    QGuiApplication app(argc, argv);
    mszip_tests();
    yaml_tests();
    manifest_tests();
    category_tests();
    index_tests();
    catalog_tests();
    logo_tests();
    logo_source_tests();
    std::printf("%s (%d failures)\n", g_failures == 0 ? "PASS" : "FAIL", g_failures);
    return g_failures == 0 ? 0 : 1;
}
