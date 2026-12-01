#include "lsw/agent/pkg/byte_rate.hpp"
#include "lsw/agent/pkg/job_book.hpp"
#include "lsw/agent/pkg/package_job.hpp"
#include "lsw/agent/pkg/self_guard.hpp"
#include "lsw/agent/pkg/winget_command.hpp"
#include "lsw/agent/pkg/winget_exit.hpp"
#include "lsw/agent/pkg/winget_output.hpp"
#include "lsw/agent/pkg/winget_stream.hpp"
#include "lsw/agent/pkg/winget_table.hpp"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>

#ifndef LSW_PKG_FIXTURES
#error "LSW_PKG_FIXTURES must name the fixture directory"
#endif

namespace {

using namespace lsw::agent::pkg;

int g_checks = 0;

void check(bool ok, const char* label) {
    ++g_checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
}

std::string fixture(const char* name) {
    std::ifstream in(std::string{LSW_PKG_FIXTURES} + "/" + name, std::ios::binary);
    if (!in) {
        std::fprintf(stderr, "missing fixture %s\n", name);
        std::exit(1);
    }
    std::stringstream s;
    s << in.rdbuf();
    return s.str();
}

template <class F>
bool throws(F&& f) {
    try {
        f();
    } catch (const std::invalid_argument&) {
        return true;
    }
    return false;
}

const InstalledEntry* by_id(const std::vector<InstalledEntry>& list, const std::string& id) {
    const auto it = std::find_if(list.begin(), list.end(),
                                 [&](const InstalledEntry& e) { return e.id == id; });
    return it == list.end() ? nullptr : &*it;
}

void test_table_basics() {
    const auto t = WingetTable::parse(
        "Name       Id                   Version    Source\r\n"
        "--------------------------------------------------\r\n"
        "Everything voidtools.Everything 1.4.1.1032 winget\r\n");
    check(t.has_value(), "a table parses");
    check(t->headers().size() == 4, "four columns");
    check(t->rows().size() == 1 && t->rows()[0][1] == "voidtools.Everything", "the id cell");
    check(t->find({"source"}) == 3, "headers are found without case");
    check(!WingetTable::parse("No package found matching input criteria.\r\n"),
          "a message without a table is no table");
}

void test_table_wide_characters() {
    const auto t = WingetTable::parse(
        "Name     Id        Version\n"
        "--------------------------\n"
        "\xE5\xBE\xAE\xE4\xBF\xA1     Tencent.W 3.9\n"
        "Plain    Some.Id   1.0\n");
    check(t && t->rows().size() == 2, "rows with wide characters parse");
    check(t->rows()[0][0] == "\xE5\xBE\xAE\xE4\xBF\xA1", "a wide name keeps its bytes");
    check(t->rows()[0][1] == "Tencent.W", "the cell after wide characters lines up");
}

void test_list() {
    const auto all = WingetOutput::installed(fixture("list.txt"));
    check(all.size() > 30, "the installed list has every row");
    const auto* app_installer = by_id(all, "Microsoft.AppInstaller");
    check(app_installer != nullptr, "App Installer is listed");
    check(app_installer->name == "App Installer", "its name");
    check(app_installer->version == "1.29.379.0", "its version");
    check(app_installer->available == std::optional<std::string>{"1.29.380"}, "its update");
    check(app_installer->source == "winget", "its source");
    const auto* m365 = by_id(all, "ARP\\Machine\\X64\\O365HomePremRetail - en-us");
    check(m365 != nullptr, "an ARP id with spaces stays whole");
    check(m365->source.empty() && !m365->available, "an unmanaged entry has no source");
    const auto vcredist = std::count_if(all.begin(), all.end(), [](const InstalledEntry& e) {
        return e.id == "Microsoft.VCLibs.14";
    });
    check(vcredist == 1, "identical rows of two architectures collapse");
    const auto* redist = by_id(all, "Microsoft.VCRedist.2015+.x64");
    check(redist && redist->name ==
                        "Microsoft Visual C++ v14 Redistributable (x64) - 14.50.35719",
          "the widest name");
    check(all.front().name == "App Installer", "the agreement text before the table is skipped");
}

void test_upgrades_with_notes() {
    const auto text = fixture("list-upgrades.txt");
    const auto upgrades = WingetOutput::installed(text);
    check(upgrades.size() == 3, "three upgrades, the notes are not rows");
    check(upgrades[2].id == "Microsoft.VCRedist.2015+.x86" &&
              upgrades[2].available == std::optional<std::string>{"14.52.37029.0"},
          "the last upgrade");
    const auto table = WingetTable::parse(text);
    check(table->notes().size() == 2, "the two notes");
    const auto one = WingetOutput::installed(fixture("list-one.txt"));
    check(one.size() == 1 && one[0].name == "Everything 1.4.1.1032 (x64)" && !one[0].available,
          "a list without the Available column");
}

void test_pins() {
    const auto pins = WingetOutput::pins(fixture("pin-list.txt"));
    check(pins.size() == 2, "two pins");
    check(pins[0].id == "voidtools.Everything" && pins[0].type == "Pinning" &&
              pins[0].pinned_version.empty(),
          "a pinning pin has no version");
    check(pins[1].id == "WinFsp.WinFsp" && pins[1].type == "Gating" &&
              pins[1].pinned_version == "2.1.*",
          "a gating pin keeps its version range");
    check(WingetOutput::pins("There are no pins configured.\r\n").empty(), "no pins");
}

void test_search() {
    const auto hits = WingetOutput::search(fixture("search.txt"), "vscode", "");
    check(hits.size() == 28, "every search row");
    check(hits[0].id == "Microsoft.VisualStudioCode" && hits[0].match == "moniker" &&
              hits[0].source == "winget" && hits[0].version == "1.148.0",
          "a moniker match");
    check(hits[1].match == "tag", "a tag match");
    const auto one = WingetOutput::search(fixture("search-one-source.txt"), "vscode", "winget");
    check(one.size() == 3, "the truncation note is not a row");
    check(one[2].source == "winget", "without a Source column the asked source is used");
    const auto none = WingetOutput::search("No package found matching input criteria.\r\n", "x", "");
    check(none.empty(), "nothing found");
    check(WingetOutput::match_kind("", "Spotify.Spotify", "spotify") == "id", "an id match");
    check(WingetOutput::match_kind("", "Foo.Bar", "music") == "name", "a name match");
    check(WingetOutput::match_kind("ProductCode: spotify", "Spotify.Spotify", "spotify") == "id",
          "a product code counts as the id");
    check(WingetOutput::match_kind("Command: code", "x", "code") == "command", "a command match");
}

void test_show() {
    const auto info = WingetOutput::show(fixture("show.txt"));
    check(info.has_value(), "show parses");
    check(info->id == "voidtools.Everything" && info->name == "Everything", "id and name");
    check(info->version == "1.4.1.1032" && info->publisher == "voidtools", "version and publisher");
    check(info->moniker == "everything", "moniker");
    check(info->license == "MIT" && info->license_url == "https://www.voidtools.com/License.txt",
          "license");
    check(info->homepage == "https://www.voidtools.com/", "homepage");
    check(info->release_notes_url == "https://www.voidtools.com/Changes.txt", "release notes url");
    check(info->installer_type == "wix", "installer type");
    check(info->tags.size() == 12 && info->tags.front() == "directory", "tags");
    check(info->description.rfind("Everything is a search engine", 0) == 0, "one-line description");

    const auto deps = WingetOutput::show(fixture("show-dependencies.txt"));
    check(deps && deps->dependencies.size() == 1 &&
              deps->dependencies[0] == "Microsoft.UI.Xaml.2.8",
          "package dependencies");
    check(deps->installer_type == "msix", "msix");

    const auto none = WingetOutput::show(fixture("show-no-installer.txt"));
    check(none && none->installer_type.empty(), "no applicable installer");
    check(none->description.find('\n') != std::string::npos, "a multi-line description");

    const auto store = WingetOutput::show(fixture("show-msstore.txt"));
    check(store && store->id == "9NCBCSZSJRSB" && store->name == "Spotify - Music and Podcasts",
          "a store package");
    check(store->installer_type == "msstore", "store installer");

    const auto versions = WingetOutput::versions(fixture("show-versions.txt"));
    check(versions.size() > 30 && versions.front() == "1.148.0", "versions, newest first");
}

void test_sources_and_version() {
    check(WingetOutput::version(fixture("version.txt")) == std::optional<std::string>{"1.29.380"},
          "the winget version");
    check(!WingetOutput::version("'winget' is not recognized as an internal or external command"),
          "no version");
    check(WingetOutput::at_least("1.29.380", 1, 6), "new enough");
    check(!WingetOutput::at_least("1.4.10173", 1, 6), "too old");
    const auto names = WingetOutput::source_names(fixture("source-list.txt"));
    check(names.size() == 3 && names[0] == "msstore" && names[1] == "winget", "source names");
    const auto stamp = WingetOutput::source_updated(fixture("source-details.txt"));
    check(stamp && stamp->year == 2026 && stamp->month == 12 && stamp->day == 1 &&
              stamp->hour == 14 && stamp->minute == 7 && stamp->second == 35,
          "the source's update time");
}

void test_found_line() {
    const auto f = WingetOutput::found(fixture("install.txt"), "voidtools.Everything");
    check(f && f->name == "Everything" && f->version == "1.4.1.1032", "the found line");
    const auto u = WingetOutput::found("Found Everything 1.4.1.1032 (x64) [voidtools.Everything]\r\n",
                                       "VOIDTOOLS.everything");
    check(u && u->name == "Everything 1.4.1.1032 (x64)" && u->version.empty(),
          "found matches the id without case");
    check(WingetOutput::installer_exit_code("Installer failed with exit code: 1603\r\n") == 1603,
          "the installer's exit code");
}

void test_stream_progress() {
    WingetStream s{"voidtools.Everything"};
    std::string log;
    log += s.feed("Found Everything [voidtools.Everything] Version 1.4.1.1032\r\n");
    check(s.take_changed() && s.name() == "Everything" && s.version() == "1.4.1.1032",
          "the stream finds the name");
    log += s.feed("\x1b[?25lDownloading https://www.voidtools.com/Everything-1.4.1.1032.x64.msi\r\n");
    check(s.phase() == WingetStream::Phase::Downloading && s.take_changed(), "downloading");
    log += s.feed("  \xE2\x96\x88\xE2\x96\x88\xE2\x96\x92\xE2\x96\x92  512 KB / 2.00 MB\r");
    check(s.bytes() == 512U * 1024U && s.total_bytes() == 2U * 1024U * 1024U,
          "bytes from the progress bar");
    check(s.take_changed() && !s.take_changed(), "progress is a change, once");
    log += s.feed("  \xE2\x96\x88\xE2\x96\x88\xE2\x96\x88\xE2\x96\x88  2.00 MB / 2.00 MB\r\n");
    check(s.bytes() == s.total_bytes(), "the download completes");
    log += s.feed("Successfully verified installer hash\r\nStarting package install...\r\n  -\b\\\b|");
    check(s.phase() == WingetStream::Phase::Installing, "installing");
    log += s.feed("\b \r\x1b[2KSuccessfully installed\r\n");
    log += s.finish();
    check(log.find("MB /") == std::string::npos, "progress bars stay out of the log");
    check(log.find("Successfully installed\n") != std::string::npos, "the result is in the log");
    check(log.find("Found Everything") == 0, "the log starts with the found line");
    check(log.find('\x1b') == std::string::npos, "no escape sequences in the log");
}

void test_stream_repaints() {
    WingetStream s{"x.y"};
    std::string log = s.feed("Downloading https://example.com/x.msi\r\n"
                             "  \xE2\x96\x88\xE2\x96\x88\xE2\x96\x92\xE2\x96\x92  1.00 MB / 2.00 MB");
    check(log == "Downloading https://example.com/x.msi\n", "a finished line goes to the log");
    check(s.bytes() == 1024U * 1024U, "progress on the cursor's line");
    (void)s.take_changed();
    log = s.feed("\x1b[2;9H1.50");
    check(s.bytes() == 1536U * 1024U && s.take_changed(),
          "a pseudo console repaint of the changed cells only");
    log = s.feed("\r\x1b[K\x1b[?25hSuccessfully verified installer hash\r\n");
    check(log == "Successfully verified installer hash\n", "the bar's line reused for text");
    check(s.phase() == WingetStream::Phase::Installing, "then installing");
    log = s.feed("\x1b[4;1HDone");
    log += s.finish();
    check(log == "Done\n", "the cursor placed on a later line ends the earlier one");
}

void test_stream_split_sequences() {
    WingetStream s{"x.y"};
    std::string log = s.feed("Hello\x1b[");
    log += s.feed("3Cworld\x1b]0;title\x07!\r\n");
    check(log == "Hello   world!\n", "sequences split across chunks, cursor-forward as spaces");
    log = s.feed("abc\x1b[1Gxy\r\n");
    check(log == "xyc\n", "column 1 overwrites");
}

void test_exit_codes() {
    auto v = WingetExit::classify(0, "", Action::Install, "lsw");
    check(v.state == ItemState::Done && !v.message && !v.hresult, "success");
    v = WingetExit::classify(3010, "", Action::Install, "lsw");
    check(v.state == ItemState::RestartNeeded, "3010 needs a restart");
    v = WingetExit::classify(1641, "", Action::Uninstall, "lsw");
    check(v.state == ItemState::RestartNeeded, "1641 needs a restart");
    v = WingetExit::classify(static_cast<int>(0x8A150109U), "", Action::Install, "lsw");
    check(v.state == ItemState::RestartNeeded && v.hresult == std::optional<std::string>{"0x8A150109"},
          "the reboot-to-finish HRESULT");
    v = WingetExit::classify(static_cast<int>(0x8A150049U),
                             "Installer failed with exit code: 3010\r\n", Action::Install, "lsw");
    check(v.state == ItemState::RestartNeeded, "an installer's 3010 behind an MSI failure");
    v = WingetExit::classify(-1978335212, "No package found matching input criteria.",
                             Action::Install, "lsw");
    check(v.state == ItemState::Failed && v.hresult == std::optional<std::string>{"0x8A150014"} &&
              v.message == std::optional<std::string>{"no packages found"},
          "no package found");
    v = WingetExit::classify(static_cast<int>(0x8A150056U), "", Action::Install, "anna");
    check(v.state == ItemState::Failed && v.message && v.message->find("retry as anna") !=
                                                           std::string::npos,
          "an installer that refuses elevation says whom to retry as");
    v = WingetExit::classify(static_cast<int>(0x8A15002BU), "", Action::Upgrade, "lsw");
    check(v.state == ItemState::Done && v.message == std::optional<std::string>{"already up to date"},
          "no applicable upgrade is not a failure");
    v = WingetExit::classify(static_cast<int>(0x8A150049U), "Installer failed with exit code: 1603",
                             Action::Install, "lsw");
    check(v.message == std::optional<std::string>{"running MSI install failed (installer exit code 1603)"},
          "the installer's code joins the message");
    v = WingetExit::classify(static_cast<int>(0x8A15010CU), "", Action::Install, "lsw");
    check(v.state == ItemState::Cancelled, "a cancelled installer");
    v = WingetExit::classify(static_cast<int>(0x8A15FFFFU), "", Action::Install, "lsw");
    check(v.message == std::optional<std::string>{"winget failed with 0x8A15FFFF"}, "an unknown HRESULT");
    v = WingetExit::classify(5, "", Action::Install, "lsw");
    check(v.message == std::optional<std::string>{"the installer failed with exit code 5"} && !v.hresult,
          "a plain exit code");
}

void test_command_lines() {
    check(WingetCommand::quote("plain") == "plain", "plain args stay");
    check(WingetCommand::quote("") == "\"\"", "an empty arg is quoted");
    check(WingetCommand::quote("a b") == "\"a b\"", "spaces are quoted");
    check(WingetCommand::quote("ARP\\Machine\\X64\\a b\\") == "\"ARP\\Machine\\X64\\a b\\\\\"",
          "a trailing backslash is doubled inside quotes");
    check(WingetCommand::quote("say \"hi\"") == "\"say \\\"hi\\\"\"", "quotes are escaped");

    PackageItem item;
    item.id = "voidtools.Everything";
    item.action = Action::Install;
    item.version = "1.4.1.1032";
    const auto args = WingetCommand::item(item, std::string{"machine"}, false);
    const std::string line = WingetCommand::command_line("winget.exe", args);
    check(line == "winget.exe install --id voidtools.Everything --exact --version 1.4.1.1032 "
                  "--scope machine --silent --accept-package-agreements "
                  "--accept-source-agreements --disable-interactivity",
          "an install command line");
    item.action = Action::Uninstall;
    item.version.reset();
    const auto un = WingetCommand::command_line("winget.exe", WingetCommand::item(item, std::nullopt, true));
    check(un == "winget.exe uninstall --id voidtools.Everything --exact --interactive "
                "--accept-source-agreements",
          "an interactive uninstall has no package agreements and allows prompts");
    check(WingetCommand::command_line("winget", WingetCommand::source_update()) ==
              "winget source update --disable-interactivity",
          "a source refresh");
    const auto search = WingetCommand::command_line(
        "winget", WingetCommand::search("-x y", std::string{"msstore"}, true, 50));
    check(search == "winget search --query \"-x y\" --source msstore --exact --count 50 "
                    "--accept-source-agreements --disable-interactivity",
          "a query that looks like an option goes behind --query");
}

bool refused(std::string_view id, std::string_view name, std::string_view publisher,
             std::string_view because) {
    const auto why = SelfGuard::refusal(id, name, publisher);
    return why && why->find(because) != std::string::npos;
}

void test_self_guard() {
    check(refused("ARP\\Machine\\X64\\LSW Guest Agent", "", "", "LSW's own"), "LSW in the id");
    check(refused("x", "Windows Driver Package - accel-virt (Display)", "", "LSW's own"),
          "an accel-virt driver");
    check(refused("x", "Something", "LSW", "LSW's own"), "LSW as publisher");
    check(!SelfGuard::refusal("Foo.Lswatch", "Lswatch", "Foo"), "lsw only as a word");

    check(refused("WinFsp.WinFsp", "WinFsp 2025", "", "shared folders need WinFsp"),
          "WinFsp by its winget id");
    check(refused("ARP\\Machine\\X86\\{7E2C4A38-0000-0000-0000-000000000000}", "WinFsp 2025",
                  "Navimatics LLC", "WinFsp"),
          "WinFsp by its ARP name");
    check(refused("x", "Something", "Navimatics LLC", "WinFsp"), "WinFsp by its publisher");
    check(refused("WinFsp.Something", "Other", "Other", "WinFsp"), "a WinFsp.* id");

    check(refused("RedHat.VirtIO", "Virtio-win-driver-installer", "Red Hat, Inc.", "virtio-win"),
          "the virtio-win driver installer");
    check(refused("ARP\\Machine\\X64\\Virtio-win-guest-tools", "Virtio-win-guest-tools", "", "virtio-win"),
          "the virtio-win guest tools");
    check(refused("x", "Windows Driver Package - Red Hat, Inc. (netkvm) Net  (04/14/2025 100.101.104.27100)",
                  "Red Hat, Inc.", "virtio-win"),
          "a virtio driver package");
    check(refused("x", "Red Hat VirtIO SCSI controller", "", "virtio-win"), "a VirtIO device driver");
    check(!SelfGuard::refusal("RedHat.Podman", "Podman", "Red Hat, Inc."),
          "other Red Hat software may go");
    check(!SelfGuard::refusal("Microsoft.VCLibs.14", "Microsoft Visual C++", "Microsoft"),
          "others are not guarded");
}

std::string fixed_clock() {
    return "2026-12-01T14:07:35Z";
}

int g_tick = 0;
std::string ticking_clock() {
    return "2026-12-01T14:07:" + std::to_string(10 + g_tick++) + "Z";
}

void test_item_times_and_reasons() {
    g_tick = 0;
    JobBook book{ticking_clock};
    const std::string id = book.add(JobBook::parse_ops(
        R"([{"action":"install","id":"a"},{"action":"install","id":"b"}])"_json),
        std::nullopt, false, "manager");
    const auto fresh = book.find(id)->to_json()["items"][0];
    check(fresh.contains("started_at") && fresh["started_at"].is_null() &&
              fresh["finished_at"].is_null() && fresh["bytes_per_second"].is_null() &&
              fresh["reason"].is_null(),
          "a queued item has the new fields, all null");
    (void)book.update(id, 0, [](PackageItem& i) {
        i.state = ItemState::Downloading;
        i.bytes_per_second = 1000;
    });
    const PackageItem& a = book.find(id)->items[0];
    check(a.started_at.has_value() && !a.finished_at, "started when it leaves the queue");
    const auto started = *a.started_at;
    check(a.bytes_per_second == std::optional<std::uint64_t>{1000}, "a speed while downloading");
    (void)book.update(id, 0, [](PackageItem& i) { i.state = ItemState::Installing; });
    check(!a.bytes_per_second && a.started_at == started,
          "no speed once installing, the start time stays");
    (void)book.update(id, 0, [](PackageItem& i) {
        i.state = ItemState::Done;
    });
    check(a.finished_at.has_value() && *a.finished_at != started, "finished when it ends");
    (void)book.cancel(id, std::nullopt);
    const PackageItem& b = book.find(id)->items[1];
    check(b.reason == std::optional<std::string>{"cancelled"} && b.finished_at && !b.started_at,
          "a queued item cancelled: reason, end time, never started");
    const auto j = book.find(id)->to_json()["items"][0];
    check(j["started_at"] == started && j["finished_at"].is_string(), "times on the wire");

    JobBook again{ticking_clock};
    again.load(book.save());
    check(again.find(id)->items[0].started_at == started &&
              again.find(id)->items[1].reason == std::optional<std::string>{"cancelled"},
          "times and reasons survive a restart");

    JobBook running{ticking_clock};
    const std::string r = running.add(JobBook::parse_ops(R"([{"action":"install","id":"a"}])"_json),
                                      std::nullopt, false, "cli");
    (void)running.update(r, 0, [](PackageItem& i) { i.state = ItemState::Installing; });
    JobBook restarted{ticking_clock};
    restarted.load(running.save());
    (void)restarted.recover();
    const PackageItem& x = restarted.find(r)->items[0];
    check(x.reason == std::optional<std::string>{"agent_restarted"} && x.finished_at,
          "the restart has its reason and end time");
}

void test_exit_reasons() {
    const auto reason_of = [](int code, std::string_view output = {}) {
        return WingetExit::classify(code, output, Action::Install, "lsw").reason.value_or("");
    };
    check(WingetExit::classify(0, "", Action::Install, "lsw").reason == std::nullopt,
          "success has no reason");
    check(reason_of(-1978335212) == "not_found", "not found");
    check(reason_of(3010) == "restart_needed", "restart");
    check(reason_of(static_cast<int>(0x8A150056U)) == "refuses_elevation", "refuses elevation");
    check(reason_of(static_cast<int>(0x8A15002BU)) == "up_to_date", "up to date");
    check(reason_of(static_cast<int>(0x8A15010CU)) == "cancelled", "the user cancelled");
    check(reason_of(static_cast<int>(0x8A150101U)) == "in_use", "in use");
    check(reason_of(static_cast<int>(0x8A150068U)) == "pinned", "pinned");
    check(reason_of(static_cast<int>(0x8A150049U)) == "installer_failed", "an MSI failure");
    check(reason_of(1603) == "installer_failed", "an installer's own code");
    check(reason_of(static_cast<int>(0x8A150003U)) == "winget_failed", "winget itself failed");
}

void test_byte_rate() {
    ByteRate r;
    r.sample(0, 0);
    check(!r.per_second(), "no speed from one sample");
    r.sample(100, 50'000);
    check(!r.per_second(), "samples too close together wait");
    r.sample(1000, 1'000'000);
    check(r.per_second() == std::optional<std::uint64_t>{1'000'000}, "a million bytes in a second");
    r.sample(2000, 4'000'000);
    check(r.per_second() == std::optional<std::uint64_t>{2'000'000}, "averaged with the last speed");
    r.sample(2500, 100);
    check(r.per_second() == std::optional<std::uint64_t>{2'000'000}, "a restarted count starts over");
}

void test_job_book_ops() {
    check(throws([] { (void)JobBook::parse_ops(nlohmann::json::array()); }), "no ops");
    check(throws([] { (void)JobBook::parse_ops(R"([{"action":"remove","id":"a"}])"_json); }),
          "an unknown action");
    check(throws([] { (void)JobBook::parse_ops(R"([{"action":"install","id":"*"}])"_json); }),
          "* only upgrades");
    check(throws([] { (void)JobBook::parse_ops(R"([{"action":"install","id":"a","source":"x"}])"_json); }),
          "an unknown source");
    check(throws([] { (void)JobBook::parse_scope(R"({"scope":"everyone"})"_json); }), "a bad scope");
    const auto ops = JobBook::parse_ops(
        R"([{"action":"install","id":"a","version":"1.0","source":"winget"},{"action":"upgrade","id":"*"}])"_json);
    check(ops.size() == 2 && ops[0].version == std::optional<std::string>{"1.0"} &&
              ops[1].action == Action::Upgrade,
          "ops parse");
    JobBook book{fixed_clock};
    check(throws([&] { (void)book.add(ops, std::nullopt, false, "someone"); }), "a bad origin");
}

void test_job_book_states() {
    JobBook book{fixed_clock};
    const auto ops = JobBook::parse_ops(
        R"([{"action":"install","id":"a"},{"action":"install","id":"b"},{"action":"uninstall","id":"c"}])"_json);
    const std::string id = book.add(ops, std::string{"user"}, false, "cli");
    check(id == "pkg-20261201-140735-1", "a job id from the time");
    check(book.add(ops, std::nullopt, false, "manager") == "pkg-20261201-140735-2",
          "ids stay unique in the same second");
    const auto next = book.next_item();
    check(next && next->first == id && next->second == 0, "the first item of the first job");
    check(book.update(id, 0, [](PackageItem& i) { i.state = ItemState::Downloading; }),
          "a running item changes");
    const auto running = book.cancel(id, std::nullopt);
    check(running.size() == 1 && running[0] == 0, "cancel reports the running item");
    const PackageJob* job = book.find(id);
    check(job->items[1].state == ItemState::Cancelled && job->items[2].state == ItemState::Cancelled,
          "queued items are cancelled at once");
    check(!job->finished_at, "the job runs while its item does");
    check(book.update(id, 0, [](PackageItem& i) { i.state = ItemState::Cancelled; }),
          "the running item ends cancelled");
    check(job->finished_at == std::optional<std::string>{"2026-12-01T14:07:35Z"}, "then the job ends");
    check(!book.update(id, 0, [](PackageItem& i) { i.state = ItemState::Done; }),
          "a finished item never changes again");
    check(throws([&] { (void)book.cancel("nope", std::nullopt); }), "cancel an unknown job");
    check(throws([&] { (void)book.cancel(id, 7); }), "cancel an unknown item");
    const auto j = job->to_json();
    check(j["scope"] == "user" && j["origin"] == "cli" && j["items"].size() == 3, "job json");
    check(j["items"][0]["state"] == "cancelled" && j["items"][0]["bytes"].is_null() &&
              j["items"][0]["action"] == "install" && j["items"][2]["action"] == "uninstall",
          "item json");
    check(!j["items"][0].contains("kind") && !j["items"][0].contains("source"),
          "internal fields stay off the wire");
}

void test_job_book_expand() {
    JobBook book{fixed_clock};
    const std::string id = book.add(JobBook::parse_ops(R"([{"action":"upgrade","id":"*"}])"_json),
                                    std::nullopt, false, "manager");
    std::vector<PackageItem> into(2);
    into[0].id = "x";
    into[0].action = Action::Upgrade;
    into[1].id = "y";
    into[1].action = Action::Upgrade;
    book.expand(id, 0, into);
    check(book.find(id)->items.size() == 2 && book.find(id)->items[1].id == "y", "* expands");
    const std::string empty = book.add(JobBook::parse_ops(R"([{"action":"upgrade","id":"*"}])"_json),
                                       std::nullopt, false, "manager");
    (void)book.update(empty, 0, [](PackageItem& i) {
        i.state = ItemState::Done;
        i.message = "everything is up to date";
    });
    check(book.find(empty)->finished_at.has_value(), "nothing to upgrade finishes the job");
}

void test_job_book_persistence() {
    JobBook book{fixed_clock};
    const auto ops = JobBook::parse_ops(
        R"([{"action":"install","id":"a","source":"winget"},{"action":"install","id":"b"}])"_json);
    const std::string id = book.add(ops, std::string{"machine"}, true, "manager");
    (void)book.update(id, 0, [](PackageItem& i) {
        i.state = ItemState::Installing;
        i.bytes = 10;
        i.total_bytes = 20;
    });
    const std::string saved = book.save().dump();

    JobBook again{fixed_clock};
    again.load(nlohmann::json::parse(saved));
    const auto changed = again.recover();
    check(changed.size() == 1 && changed[0] == id, "the running job changes on recovery");
    const PackageJob* job = again.find(id);
    check(job && job->interactive && job->scope == std::optional<std::string>{"machine"},
          "the job's settings survive");
    check(job->items[0].source == std::optional<std::string>{"winget"}, "an item's source survives");
    check(job->items[0].state == ItemState::Failed &&
              job->items[0].message == std::optional<std::string>{"the agent restarted"},
          "the running item failed with the restart");
    check(job->items[1].state == ItemState::Failed, "the queued item too");
    check(job->finished_at.has_value(), "the job is finished");
    check(!again.next_item(), "nothing runs after recovery");

    again.load(nlohmann::json::parse("{\"jobs\": [1, {\"job\": \"\"}, {\"job\": 7}, "
                                     "{\"job\": \"x\", \"items\": [{\"id\": 3}]}]}"));
    check(again.list(std::nullopt).empty(), "junk and mistyped jobs on disk are skipped");
    again.load(nlohmann::json::parse(R"({"version": 99, "jobs": [{"job": "j", "origin": "cli",
        "started_at": "s", "finished_at": "f", "later": {"a": 1},
        "items": [{"id": "a", "action": "install", "state": "done", "later": true}]}]})"));
    check(again.list(std::nullopt).size() == 1 && again.find("j")->items[0].state == ItemState::Done,
          "a later format's unknown fields are ignored");
    again.load(nlohmann::json::object());
    check(again.list(std::nullopt).empty(), "no file, no jobs");
}

void test_job_book_prune_and_list() {
    JobBook book{fixed_clock};
    const auto ops = JobBook::parse_ops(R"([{"action":"install","id":"a"}])"_json);
    std::vector<std::string> ids;
    for (int i = 0; i < 25; ++i) {
        ids.push_back(book.add(ops, std::nullopt, false, "manager"));
        if (i != 3) {
            (void)book.update(ids.back(), 0, [](PackageItem& it) { it.state = ItemState::Done; });
        }
    }
    const auto listed = book.list(std::nullopt);
    check(listed.size() == 21, "the running job plus the last 20 finished");
    check(listed[0]["job"] == ids[3], "the old running job is listed");
    check(book.list(ids[0]).size() == 1, "an old finished job is still found by id");
    check(throws([&] { (void)book.list(std::string{"nope"}); }), "an unknown job");
    const auto removed = book.prune();
    check(removed.size() == 4, "four old finished jobs go");
    check(book.find(ids[3]) != nullptr, "the running job stays");
    check(book.find(ids[0]) == nullptr, "the oldest finished job went");
}

}

int main() {
    test_table_basics();
    test_table_wide_characters();
    test_list();
    test_upgrades_with_notes();
    test_pins();
    test_search();
    test_show();
    test_sources_and_version();
    test_found_line();
    test_stream_progress();
    test_stream_repaints();
    test_stream_split_sequences();
    test_exit_codes();
    test_command_lines();
    test_self_guard();
    test_job_book_ops();
    test_job_book_states();
    test_job_book_expand();
    test_job_book_persistence();
    test_job_book_prune_and_list();
    test_item_times_and_reasons();
    test_exit_reasons();
    test_byte_rate();
    std::printf("lsw_agent_pkg_test: %d checks passed\n", g_checks);
    return 0;
}
