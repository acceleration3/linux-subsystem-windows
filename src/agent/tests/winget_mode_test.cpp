#include "lsw/winget/records.hpp"
#include "lsw/winget/request.hpp"

#include <nlohmann/json.hpp>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

namespace {

using namespace lsw::winget;
using nlohmann::json;

int g_checks = 0;

void check(bool ok, const char* label) {
    ++g_checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
}

Request parsed(const std::vector<std::string>& args) {
    const auto r = RequestParser::parse(args);
    if (const auto* e = std::get_if<UsageError>(&r)) {
        std::fprintf(stderr, "unexpected usage error: %s\n", e->message.c_str());
        std::exit(1);
    }
    return std::get<Request>(r);
}

std::string refused(const std::vector<std::string>& args) {
    const auto r = RequestParser::parse(args);
    const auto* e = std::get_if<UsageError>(&r);
    return e != nullptr ? e->message : std::string{};
}

json one_line(const std::string& text) {
    check(text.find('\n') == std::string::npos, "a record is one line");
    return json::parse(text);
}

void test_parse_verbs() {
    check(parsed({"probe"}).verb == Verb::Probe, "probe");
    const auto find = parsed({"find", "--query", "visual studio code", "--limit", "20", "--source", "winget"});
    check(find.verb == Verb::Find && find.query == "visual studio code", "find query");
    check(find.limit == 20 && find.source == "winget" && !find.exact, "find limit and source");
    const auto exact = parsed({"find", "--id=Microsoft.VisualStudioCode", "--versions"});
    check(exact.id == "Microsoft.VisualStudioCode" && exact.versions, "find --id= and --versions");

    const auto list = parsed({"list", "--upgrades", "--scope", "machine"});
    check(list.verb == Verb::List && list.upgrades_only && list.scope == Scope::Machine, "list upgrades machine");

    const auto install = parsed({"install", "--id", "Git.Git", "--version", "2.47.0", "--scope", "user",
                                 "--interactive", "--force", "--location", "C:\\Tools\\Git", "--log",
                                 "C:\\ProgramData\\LSW\\packages\\1.log", "--override", "/VERYSILENT /NORESTART",
                                 "--custom", "/o:PathOption=Cmd", "--cancel-on-stdin"});
    check(install.verb == Verb::Install && install.id == "Git.Git" && install.version == "2.47.0", "install ids");
    check(install.scope == Scope::User && install.interactive && install.force, "install flags");
    check(install.location == "C:\\Tools\\Git" && install.override_args == "/VERYSILENT /NORESTART", "install paths");
    check(install.custom_args == "/o:PathOption=Cmd" && install.cancel_on_stdin, "install custom and cancel");
    check(install.changes_packages(), "install changes packages");

    const auto upgrade = parsed({"upgrade", "--id", "7zip.7zip"});
    check(upgrade.verb == Verb::Upgrade && upgrade.scope == Scope::Any, "upgrade");
    const auto uninstall = parsed({"uninstall", "--id", "7zip.7zip", "--scope=machine", "--force"});
    check(uninstall.verb == Verb::Uninstall && uninstall.force && uninstall.scope == Scope::Machine, "uninstall");
    check(!parsed({"list"}).changes_packages(), "list changes nothing");

    const auto wide = parsed({"find", "--query", "\xe8\xa8\x80\xe8\xaa\x9e"});
    check(wide.query == "\xe8\xa8\x80\xe8\xaa\x9e", "a query keeps any script");

    const auto show = parsed({"show", "--id", "Git.Git", "--source", "winget", "--versions", "--trace"});
    check(show.verb == Verb::Show && show.id == "Git.Git" && show.versions && show.trace, "show");
    check(!show.changes_packages(), "show changes nothing");
    check(parsed({"probe", "--trace"}).trace, "every command takes --trace");
    check(parsed({"--help"}).help && parsed({"help"}).help, "help");
}

void test_parse_refusals() {
    check(refused({}) == "no command", "empty");
    check(refused({"search"}).find("unknown command") != std::string::npos, "unknown verb");
    check(refused({"find"}) == "find needs --id or --query", "find needs a target");
    check(refused({"install"}) == "install needs --id", "install needs id");
    check(refused({"uninstall", "--query", "x"}).find("does not take") != std::string::npos, "uninstall --query");
    check(refused({"list", "--version", "1"}).find("does not take") != std::string::npos, "list --version");
    check(refused({"uninstall", "--id", "a", "--location", "C:\\"}).find("does not take") != std::string::npos,
          "uninstall --location");
    check(refused({"probe", "--id", "a"}).find("does not take") != std::string::npos, "probe takes nothing");
    check(refused({"install", "--id"}) == "--id needs a value", "missing value");
    check(refused({"install", "--id", "a", "--force=yes"}) == "--force takes no value", "flag with value");
    check(refused({"install", "--id", "a", "--scope", "global"}).find("--scope takes") != std::string::npos,
          "bad scope");
    check(refused({"find", "--query", "a", "--limit", "0"}).find("--limit") != std::string::npos, "zero limit");
    check(refused({"find", "--query", "a", "--limit", "5x"}).find("--limit") != std::string::npos, "bad limit");
    check(!RequestParser::usage().empty(), "usage text");
    check(refused({"show"}) == "show needs --id", "show needs an id");
    check(refused({"show", "--id", "a", "--scope", "user"}).find("does not take") != std::string::npos,
          "show has no scope");
    check(refused({"show", "--id", "a", "--query", "b"}).find("does not take") != std::string::npos,
          "show takes no query");
}

void test_cancel_lines() {
    check(RequestParser::is_cancel_line("cancel"), "cancel");
    check(RequestParser::is_cancel_line("cancel\r\n"), "cancel crlf");
    check(RequestParser::is_cancel_line("  cancel "), "cancel padded");
    check(!RequestParser::is_cancel_line("cancelled"), "not cancelled");
    check(!RequestParser::is_cancel_line(""), "not empty");
}

void test_package_record() {
    PackageRecord p;
    p.id = "Microsoft.VisualStudioCode";
    p.name = "Microsoft Visual Studio Code";
    p.source = "winget";
    p.installed = true;
    p.installed_version = "1.95.0";
    p.latest_version = "1.96.2";
    p.update_available = true;
    p.scope = "user";
    p.location = "C:\\Users\\lsw\\AppData\\Local\\Programs\\Microsoft VS Code";
    p.versions = {"1.96.2", "1.96.1"};
    const auto j = one_line(Records::package(p));
    check(j["type"] == "package" && j["id"] == "Microsoft.VisualStudioCode", "package type and id");
    check(j["installed"] == true && j["update_available"] == true, "package booleans");
    check(j["installed_version"] == "1.95.0" && j["latest_version"] == "1.96.2", "package versions");
    check(j["scope"] == "user" && j["location"] == p.location && j["source"] == "winget", "package scope");
    check(j["versions"].size() == 2 && j["versions"][0] == "1.96.2", "package version list");
    check(!j.contains("publisher") && !j.contains("installer_type"), "empty fields left out");

    PackageRecord arp;
    arp.id = "ARP\\Machine\\X64\\{0A1B}";
    arp.name = "Pilote \xc3\xa9tendu";
    arp.installed = true;
    const auto k = one_line(Records::package(arp));
    check(k["name"] == "Pilote \xc3\xa9tendu" && !k.contains("source") && !k.contains("versions"), "arp entry");
}

void test_progress_record() {
    ProgressRecord p{Operation::Install, 1, 300, 1000, 0.3, 0.0};
    const auto j = one_line(Records::progress(p));
    check(j["type"] == "progress" && j["op"] == "install" && j["state"] == "downloading", "download progress");
    check(j["bytes_downloaded"] == 300 && j["bytes_required"] == 1000 && j["download"] == 0.3, "download bytes");

    ProgressRecord u{Operation::Uninstall, 1, 0, 0, 0.0, 0.5};
    const auto k = one_line(Records::progress(u));
    check(k["op"] == "uninstall" && k["state"] == "uninstalling" && k["install"] == 0.5, "uninstall progress");
    check(!k.contains("bytes_downloaded"), "uninstall has no bytes");

    check(Records::install_state(0) == "queued" && Records::install_state(2) == "installing", "install states");
    check(Records::install_state(3) == "post_install" && Records::install_state(4) == "finished", "late states");
    check(Records::install_state(9) == "unknown" && Records::install_state(-1) == "unknown", "unknown state");
    check(Records::uninstall_state(2) == "post_uninstall", "uninstall states");
}

void test_result_record() {
    ResultRecord ok{.op = Operation::Upgrade, .id = "Git.Git", .version = "2.47.1"};
    const auto j = one_line(Records::result(ok));
    check(j["type"] == "result" && j["op"] == "upgrade" && j["ok"] == true && j["status"] == "ok", "ok result");
    check(j["version"] == "2.47.1" && !j.contains("extended_error"), "ok result fields");

    ResultRecord failed{.op = Operation::Install, .id = "X", .status = 6};
    failed.extended_error = static_cast<std::int32_t>(0x8A150009U);
    failed.installer_error = 1603;
    failed.reboot_required = true;
    const auto k = one_line(Records::result(failed));
    check(k["ok"] == false && k["status"] == "install_error" && k["status_code"] == 6, "install error");
    check(k["extended_error"] == "0x8A150009" && k["installer_error"] == 1603, "error codes");
    check(k["reboot_required"] == true, "reboot");

    ResultRecord cancelled{.op = Operation::Uninstall, .id = "X"};
    cancelled.cancelled = true;
    const auto c = one_line(Records::result(cancelled));
    check(c["status"] == "cancelled" && c["ok"] == false && c["op"] == "uninstall", "cancelled");

    ResultRecord present{.op = Operation::Install, .id = "jqlang.jq", .version = "1.8.2"};
    present.already_installed = true;
    present.extended_error = static_cast<std::int32_t>(0x8A150061U);
    const auto a = one_line(Records::result(present));
    check(a["status"] == "already_installed" && a["ok"] == false && a["extended_error"] == "0x8A150061",
          "already installed");

    ResultRecord gone{.op = Operation::Uninstall, .id = "X", .status = 5};
    check(one_line(Records::result(gone))["status"] == "uninstall_error", "uninstall status names");

    check(Records::install_status(9) == "no_applicable_upgrade", "no applicable upgrade");
    check(Records::install_status(10) == "package_agreements_not_accepted", "agreements");
    check(Records::install_status(11) == "unknown", "newer statuses read as unknown");
    check(Records::connect_status(2) == "source_agreements_not_accepted", "connect status");
    check(Records::find_status(6) == "access_denied", "find status");
}

void test_other_records() {
    const auto h = one_line(Records::hello("1.29.380", "out-of-proc"));
    check(h["type"] == "hello" && h["api"] == "com" && h["version"] == "1.29.380", "hello");
    check(!one_line(Records::hello("", "")).contains("version"), "hello from an old server has no version");

    const auto d = one_line(Records::done(3, true));
    check(d["type"] == "done" && d["count"] == 3 && d["truncated"] == true, "done");

    const auto e = one_line(Records::error("activate", static_cast<std::int32_t>(0x80040154U), "Class not registered"));
    check(e["type"] == "error" && e["stage"] == "activate" && e["hresult"] == "0x80040154", "error");
    check(e["message"] == "Class not registered", "error message");
    check(!one_line(Records::error("usage", 0, "x")).contains("hresult"), "no hresult when none");

    const auto bad = one_line(Records::error("find", 0, std::string{"broken \xff utf-8"}));
    check(bad["message"].get<std::string>().find("broken") == 0, "invalid UTF-8 is replaced, not thrown");

    check(Records::installed_scope("Machine") == "machine" && Records::installed_scope("User") == "user", "scopes");
    check(Records::installed_scope("").empty(), "unknown scope");
    check(Records::hex(static_cast<std::int32_t>(0x80131629U)) == "0x80131629", "hex");

    check(Records::match_field(1) == "id" && Records::match_field(5) == "tag" && Records::match_field(0).empty() &&
              Records::match_field(99).empty(),
          "match fields");
    check(Records::installer_type(1) == "inno" && Records::installer_type(10) == "portable" &&
              Records::installer_type(0).empty() && Records::installer_type(42).empty(),
          "installer types");

    PackageRecord found;
    found.id = "7zip.7zip";
    found.match = "tag";
    const auto f = one_line(Records::package(found));
    check(f["match"] == "tag" && !f.contains("scopes"), "a found package names its match, no details");

    PackageRecord shown;
    shown.id = "Git.Git";
    shown.detailed = true;
    shown.description = "Git for Windows";
    shown.scopes = {"machine"};
    shown.tags = {"git", "vcs"};
    const auto s = one_line(Records::package(shown));
    check(s["description"] == "Git for Windows" && s["scopes"].size() == 1 && s["tags"][1] == "vcs", "details");
    check(s["architectures"].is_array() && s["architectures"].empty(), "details list what applies, even nothing");
}

void test_throttle() {
    using namespace std::chrono_literals;
    ProgressThrottle t{250ms};
    const auto t0 = ProgressThrottle::Clock::time_point{} + 10s;
    ProgressRecord p{Operation::Install, 0, 0, 0, 0.0, 0.0};
    check(t.admit(p, t0), "first report passes");
    check(!t.admit(p, t0 + 1s), "an unchanged report is dropped");
    p.state = 1;
    check(t.admit(p, t0 + 1s + 1ms), "a new state passes at once");
    p.bytes_downloaded = 10;
    check(!t.admit(p, t0 + 1s + 2ms), "bytes inside the interval are dropped");
    p.bytes_downloaded = 20;
    check(t.admit(p, t0 + 1s + 300ms), "bytes after the interval pass");
    p.state = 4;
    check(t.admit(p, t0 + 1s + 301ms), "finished always passes");
}

}

int main() {
    test_parse_verbs();
    test_parse_refusals();
    test_cancel_lines();
    test_package_record();
    test_progress_record();
    test_result_record();
    test_other_records();
    test_throttle();
    std::printf("lsw_agent_winget_mode_test: %d checks passed\n", g_checks);
    return 0;
}
