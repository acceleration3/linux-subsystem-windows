#include "lsw/agent/apps/launch_continuation.hpp"
#include "lsw/agent/apps/program_command.hpp"
#include "lsw/agent/apps/start_menu_filter.hpp"
#include "lsw/agent/apps/window_announcements.hpp"
#include "lsw/agent/core/command_line.hpp"
#include "lsw/agent/install/job_id_generator.hpp"
#include "lsw/agent/install/url_file_name.hpp"
#include "lsw/agent/rpc/params.hpp"
#include "lsw/agent/session/pending_calls.hpp"
#include "lsw/agent/session/pipe_codec.hpp"
#include "lsw/agent/session/session_routing.hpp"
#include "lsw/agent/session/session_selector.hpp"
#include "lsw/agent/system/agent_features.hpp"
#include "lsw/agent/system/basic_display_plan.hpp"
#include "lsw/agent/system/display_request.hpp"
#include "lsw/agent/system/host_link_plan.hpp"
#include "lsw/agent/system/scale_steps.hpp"
#include "lsw/agent/system/screenshot_request.hpp"
#include "lsw/agent/util/base64.hpp"
#include "lsw/agent/util/wide_string.hpp"
#include "lsw/agent/win/discovered_window.hpp"
#include "lsw/agent/win/key_strokes.hpp"
#include "lsw/agent/win/pixel_rect.hpp"
#include "lsw/agent/win/task_window.hpp"
#include "lsw/agent/win/window_move.hpp"
#include "lsw/linkproto/commands.hpp"
#include "lsw/linkproto/features.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <set>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace {

int g_checks = 0;

void check(bool ok, const char* label) {
    ++g_checks;
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", label);
        std::exit(1);
    }
}

std::vector<std::uint8_t> bytes_of(const std::string& s) {
    return {s.begin(), s.end()};
}

void test_base64_vectors() {
    using lsw::agent::util::Base64;
    check(Base64::encode(bytes_of("")) == "", "empty encodes to empty");
    check(Base64::encode(bytes_of("f")) == "Zg==", "1 byte gets two pad chars");
    check(Base64::encode(bytes_of("fo")) == "Zm8=", "2 bytes get one pad char");
    check(Base64::encode(bytes_of("foo")) == "Zm9v", "3 bytes need no padding");
    check(Base64::encode(bytes_of("foob")) == "Zm9vYg==", "4 bytes");
    check(Base64::encode(bytes_of("fooba")) == "Zm9vYmE=", "5 bytes");
    check(Base64::encode(bytes_of("foobar")) == "Zm9vYmFy", "6 bytes");
}

void test_base64_binary() {
    using lsw::agent::util::Base64;
    const std::vector<std::uint8_t> data = {0x00, 0xFF, 0x80, 0x7F, 0x00};
    const std::string encoded = Base64::encode(data);
    check(encoded == "AP+AfwA=", "binary with NULs and high bytes encodes correctly");

    for (std::size_t n = 0; n < 32; ++n) {
        const std::vector<std::uint8_t> blob(n, 0xAB);
        check(Base64::encode(blob).size() % 4 == 0, "encoded length is a multiple of 4");
    }
}

void test_url_file_name() {
    using lsw::agent::install::UrlFileName;
    check(UrlFileName::of(L"https://example.com/setup.exe") == L"setup.exe", "plain path");
    check(UrlFileName::of(L"https://example.com/a/b/c/tool.msi") == L"tool.msi", "nested path");
    check(UrlFileName::of(L"https://example.com/setup.exe?token=abc") == L"setup.exe",
          "query string is stripped");
    check(UrlFileName::of(L"https://example.com/setup.exe#frag") == L"setup.exe",
          "fragment is stripped");
    check(UrlFileName::of(L"https://example.com/setup.exe?a=1#b") == L"setup.exe",
          "query and fragment together");

    check(UrlFileName::of(L"https://example.com/") == L"download.bin", "trailing slash falls back");
    check(UrlFileName::of(L"") == L"download.bin", "empty url falls back");
    check(UrlFileName::of(L"https://example.com/?q=1") == L"download.bin",
          "query-only path falls back");
}

void test_job_ids_unique() {
    lsw::agent::install::JobIdGenerator ids;
    std::set<std::string> seen;
    for (int i = 0; i < 100; ++i) {
        check(seen.insert(ids.next()).second, "job ids never repeat");
    }

    lsw::agent::install::JobIdGenerator other;
    check(other.next() == lsw::agent::install::JobIdGenerator{}.next(),
          "a fresh generator starts from the same point");
}

void test_wide_string_case() {
    using lsw::agent::util::WideString;
    check(WideString::lower(L"C:\\Program Files\\App.EXE") == L"c:\\program files\\app.exe",
          "lower folds ASCII");
    check(WideString::upper(L"Path") == L"PATH", "upper folds ASCII");
    check(WideString::lower(L"") == L"", "lower of empty is empty");
}

void test_wide_string_affixes() {
    using lsw::agent::util::WideString;
    check(WideString::iends_with(L"C:\\Start\\App.LNK", L".lnk"), "suffix ignores case");
    check(!WideString::iends_with(L"App.lnk.exe", L".lnk"), "suffix must be at the end");
    check(!WideString::iends_with(L"lnk", L".lnk"), "a needle longer than the haystack fails");
    check(WideString::iends_with(L"anything", L""), "an empty suffix matches");
    check(WideString::istarts_with(L"Microsoft Visual C++ 2015", L"microsoft visual c++"),
          "prefix ignores case");
    check(!WideString::istarts_with(L"My Microsoft", L"Microsoft"), "prefix must be at the start");
    check(WideString::istarts_with(L"KB", L"KB"), "a prefix equal to the string matches");
}

void test_wide_string_parent_dir() {
    using lsw::agent::util::WideString;
    check(WideString::parent_dir(L"C:\\Games\\th06.exe") == std::wstring{L"C:\\Games"},
          "parent of a backslash path");
    check(WideString::parent_dir(L"C:/Games/th06.exe") == std::wstring{L"C:/Games"},
          "forward slashes separate too");
    check(!WideString::parent_dir(L"th06.exe").has_value(), "a bare name has no parent");
    check(WideString::parent_dir(L"\\th06.exe") == std::wstring{},
          "a root-relative name has an empty parent, not none");
}

std::string refusal_of(void (*call)()) {
    try {
        call();
    } catch (const std::invalid_argument& e) {
        return e.what();
    }
    return {};
}

void test_params_refusals() {
    using lsw::agent::rpc::Params;
    check(refusal_of([] { (void)Params{nlohmann::json::object(), "uia_state"}.require_hwnd(); }) ==
              "uia_state: missing hwnd",
          "absent hwnd is refused in the standard wording");
    check(refusal_of([] {
              (void)Params{nlohmann::json{{"hwnd", 0}}, "uia_state"}.require_hwnd();
          }) == "uia_state: missing hwnd",
          "a zero hwnd counts as missing");
    check(refusal_of([] {
              (void)Params{nlohmann::json::object(), "uia_subscribe_focus"}.require_pid();
          }) == "uia_subscribe_focus: missing pid",
          "absent pid is refused");
    check(refusal_of([] {
              (void)Params{nlohmann::json{{"url", ""}}, "download_install"}.require_string("url");
          }) == "download_install: missing url",
          "an empty string counts as missing");
    check(refusal_of([] {
              Params{nlohmann::json::object(), "uia_invoke"}.fail_missing("hwnd or selector");
          }) == "uia_invoke: missing hwnd or selector",
          "a combined requirement uses the same wording");
}

void test_params_values() {
    using lsw::agent::rpc::Params;
    const nlohmann::json json = {{"hwnd", 1234}, {"pid", 42}, {"path", "C:\\x"}};
    const Params p{json, "any"};
    check(p.require_hwnd() == 1234, "hwnd is read");
    check(p.require_pid() == 42, "pid is read");
    check(p.require_string("path") == "C:\\x", "a string is read");
    check(p.get("max_depth", 4) == 4, "an absent value falls back");
    check(Params{nlohmann::json::object(), "any"}.hwnd() == 0, "an absent hwnd reads as 0");
}


using lsw::agent::session::SessionInfo;
using lsw::agent::session::SessionSelector;
using lsw::agent::session::SessionState;

SessionInfo session(std::uint32_t id, const char* user, SessionState state, bool console) {
    SessionInfo s;
    s.id = id;
    s.user = user;
    s.state = state;
    s.console = console;
    return s;
}

void test_selector_default() {
    const SessionSelector a{{session(1, "Wizard", SessionState::Disconnected, false),
                             session(2, "bob", SessionState::Active, true)},
                            "wizard"};
    check(a.pick_default() == 2u, "the console session is the default");

    const SessionSelector b{{session(1, "defaultuser0", SessionState::Active, true),
                             session(3, "bob", SessionState::Active, false),
                             session(4, "WIZARD", SessionState::Active, false)},
                            "wizard"};
    check(b.pick_default() == 4u, "the wizard user's active session, case-insensitively");
    const SessionSelector c{{session(3, "bob", SessionState::Active, false),
                             session(5, "wizard", SessionState::Disconnected, false)},
                            "wizard"};
    check(c.pick_default() == 5u, "a disconnected wizard session beats someone else's");
    const SessionSelector d{{session(3, "bob", SessionState::Disconnected, false),
                             session(6, "carol", SessionState::Active, false)},
                            ""};
    check(d.pick_default() == 6u, "any active session as the last resort");
    const SessionSelector e{{session(1, "defaultuser0", SessionState::Active, true)}, "wizard"};
    check(!e.pick_default().has_value(), "OOBE's account is nobody to launch for");
    const SessionSelector f{{}, "wizard"};
    check(!f.pick_default().has_value(), "no sessions, no default");
}

void test_selector_helpers_and_gate() {
    check(SessionSelector::is_setup_account("defaultuser0"), "defaultuser0 is OOBE's");
    check(SessionSelector::is_setup_account("DefaultUser100000"), "so is defaultuser100000");
    check(!SessionSelector::is_setup_account("alice"), "a real user is not");
    check(!SessionSelector::wants_helper(session(0, "SYSTEM", SessionState::Active, false)),
          "never a helper in session 0");
    check(!SessionSelector::wants_helper(session(1, "", SessionState::Connected, true)),
          "never a helper at the logon screen");
    check(SessionSelector::wants_helper(session(1, "alice", SessionState::Disconnected, false)),
          "a disconnected user's session keeps its helper");

    const SessionSelector sel{{session(1, "defaultuser0", SessionState::Active, true),
                               session(2, "wizard", SessionState::Active, false),
                               session(3, "bob", SessionState::Active, false)},
                              "wizard"};
    check(!sel.counts_for_gate(1), "OOBE's console session does not open the gate");
    check(sel.counts_for_gate(2), "the wizard user's session does");
    check(!sel.counts_for_gate(3), "someone else's remote session does not");
    check(!sel.counts_for_gate(9), "an unknown session does not");
    const SessionSelector console_only{{session(1, "alice", SessionState::Active, true)}, ""};
    check(console_only.counts_for_gate(1), "with the wizard unknown, the console counts");
}

void test_routing_requested() {
    using lsw::agent::session::SessionRouting;
    check(!SessionRouting::requested(nlohmann::json::object(), "x").has_value(),
          "no session param means the default");
    check(SessionRouting::requested({{"session", 2}}, "x") == 2u, "an integer session is read");
    check(SessionRouting::requested({{"session", 0}}, "x") == 0u, "session 0 is explicit");
    check(!SessionRouting::requested({{"session", nullptr}}, "x").has_value(),
          "null is the same as absent");
    bool threw = false;
    try {
        (void)SessionRouting::requested({{"session", "2"}}, "launch");
    } catch (const std::invalid_argument& e) {
        threw = std::string{e.what()}.rfind("launch: ", 0) == 0;
    }
    check(threw, "a string session is refused, naming the command");
    threw = false;
    try {
        (void)SessionRouting::requested({{"session", -1}}, "x");
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    check(threw, "a negative session is refused");
    threw = false;
    try {
        (void)SessionRouting::requested({{"session", 1ULL << 40}}, "x");
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    check(threw, "a session past 32 bits is refused");

    check(SessionRouting::elevated(nlohmann::json::object()), "elevated by default");
    check(!SessionRouting::elevated({{"elevated", false}}), "elevated:false is honoured");
}

void test_routing_sub_ids() {
    using lsw::agent::session::SessionRouting;
    const std::uint64_t g = SessionRouting::global_sub_id(3, 7);
    check(SessionRouting::session_of_sub_id(g) == 3, "the session rides in the top half");
    check(SessionRouting::local_sub_id(g) == 7, "the helper's id in the bottom half");
    check(SessionRouting::global_sub_id(3, 0) == 0, "a failed subscription stays 0");
    check(g < (1ULL << 53), "small enough to survive a JSON double");

    nlohmann::json reply = {{"ok", true}, {"sub_id", 7}};
    SessionRouting::globalize_reply(reply, 3);
    check(reply["sub_id"].get<std::uint64_t>() == g, "a reply's sub_id is globalised");
    const nlohmann::json unsubscribe = {{"sub_id", g}};
    check(SessionRouting::target(unsubscribe, "uia_unsubscribe") == 3u,
          "an unsubscribe finds its helper from the sub_id alone");
    const auto down = SessionRouting::params_for_helper(unsubscribe);
    check(down["sub_id"].get<std::uint64_t>() == 7, "and reaches it in the helper's numbering");

    const nlohmann::json both = {{"sub_id", g}, {"session", 5}};
    check(SessionRouting::target(both, "x") == 5u, "an explicit session beats the sub_id");
    check(!SessionRouting::params_for_helper(both).contains("session"),
          "the helper never sees the session param");
    check(!SessionRouting::target({{"sub_id", 7}}, "x").has_value(),
          "a sub_id with no session in it goes to the default session");
    nlohmann::json no_sub = {{"windows", nlohmann::json::array()}};
    SessionRouting::globalize_reply(no_sub, 3);
    check(!no_sub.contains("sub_id"), "replies without a sub_id are left alone");
}

void test_pipe_codec() {
    using lsw::agent::session::PipeCodec;
    const nlohmann::json request = {{"id", 1}, {"cmd", "list_windows"}, {"params", {{"session", 1}}}};
    const nlohmann::json event = {{"event", "uia_window_opened"}, {"hwnd", 42}};
    const std::string bytes = PipeCodec::encode(request) + PipeCodec::encode(event);
    check(bytes.size() > 10 && bytes[0] == 1, "a control envelope, type 1 first");

    PipeCodec codec;
    std::vector<nlohmann::json> out;
    for (const char c : bytes) {
        const auto b = static_cast<std::uint8_t>(c);
        codec.feed(&b, 1);
        check(codec.drain(out), "a partial frame is not an error");
    }
    check(out.size() == 2, "both messages reassemble");
    check(out[0] == request && out[1] == event, "byte for byte");
    check(PipeCodec::is_request(out[0]) && !PipeCodec::is_event(out[0]), "a request is a request");
    check(PipeCodec::is_event(out[1]) && !PipeCodec::is_reply(out[1]), "an event is an event");
    check(PipeCodec::is_reply({{"id", 1}, {"result", {}}}), "a result is a reply");
    check(PipeCodec::is_reply({{"id", 1}, {"error", "x"}}), "an error is a reply");

    PipeCodec bad;
    const std::uint8_t garbage[] = {1, 0, 0, 0, 3, '{', '{', '{'};
    bad.feed(garbage, sizeof(garbage));
    const std::string good = PipeCodec::encode(event);
    bad.feed(reinterpret_cast<const std::uint8_t*>(good.data()), good.size());
    std::vector<nlohmann::json> after;
    check(bad.drain(after) && after.size() == 1 && bad.malformed() == 1,
          "malformed JSON is skipped and the stream goes on");

    PipeCodec huge;
    const std::uint8_t header[] = {1, 0x7F, 0xFF, 0xFF, 0xFF};
    huge.feed(header, sizeof(header));
    std::vector<nlohmann::json> none;
    check(huge.drain(none), "a big header alone is still just a partial frame");
    const std::vector<std::uint8_t> blob(PipeCodec::kMaxMessageBytes + 1, 'x');
    huge.feed(blob.data(), blob.size());
    check(!huge.drain(none), "but past the cap the stream is declared corrupt");
}

void test_pending_calls() {
    using lsw::agent::session::PendingCalls;
    using namespace std::chrono_literals;
    PendingCalls calls;
    const auto a = calls.open();
    const auto b = calls.open();
    check(a != b, "ids are unique");
    check(calls.complete(a, {{"id", a}, {"result", 1}}), "a reply is delivered");
    const auto got = calls.wait(a, 10ms);
    check(got.has_value() && (*got)["result"] == 1, "a reply that came first is still there");
    check(!calls.complete(a, nlohmann::json::object()), "a second reply is dropped");

    check(!calls.wait(b, 10ms).has_value(), "no reply is a timeout");
    check(!calls.complete(b, nlohmann::json::object()), "a late reply after a timeout is dropped");
    check(calls.in_flight() == 0, "nothing is left behind");

    const auto c = calls.open();
    std::thread closer{[&] {
        std::this_thread::sleep_for(20ms);
        calls.close("the session helper in session 1 went away");
    }};
    const auto started = std::chrono::steady_clock::now();
    bool woke = false;
    try {
        (void)calls.wait(c, 10s);
    } catch (const std::runtime_error& e) {
        woke = std::string{e.what()}.find("went away") != std::string::npos;
    }
    closer.join();
    check(woke, "closing fails the waiter with the reason");
    check(std::chrono::steady_clock::now() - started < 5s, "and does so promptly");
    bool refused = false;
    try {
        (void)calls.open();
    } catch (const std::runtime_error&) {
        refused = true;
    }
    check(refused, "nothing new is sent on a closed channel");
}

void test_command_line() {
    using lsw::agent::core::CommandLine;
    check(CommandLine::parse({}).mode == CommandLine::Mode::Foreground,
          "no arguments is the foreground");
    check(CommandLine::parse({L"--service"}).mode == CommandLine::Mode::Service, "--service");
    const auto helper = CommandLine::parse({L"--session", L"--pipe", L"\\\\.\\pipe\\x"});
    check(helper.mode == CommandLine::Mode::SessionHelper && helper.pipe == L"\\\\.\\pipe\\x" &&
              helper.error.empty(),
          "--session --pipe NAME");
    check(!CommandLine::parse({L"--session"}).error.empty(), "a helper needs its pipe");
    check(!CommandLine::parse({L"--pipe"}).error.empty(), "--pipe needs a name");
    check(!CommandLine::parse({L"--service", L"--pipe", L"x"}).error.empty(),
          "--pipe is for helpers only");
    check(!CommandLine::parse({L"--service", L"--session"}).error.empty(), "one mode at a time");
    check(!CommandLine::parse({L"--srevice"}).error.empty(), "a typo is an error, not the foreground");
    const auto winget = CommandLine::parse({L"--winget", L"install", L"--id", L"jqlang.jq", L"--service"});
    check(winget.mode == CommandLine::Mode::Winget && winget.error.empty(), "--winget is a mode");
    check(winget.winget_args.size() == 4 && winget.winget_args[0] == L"install" &&
              winget.winget_args[3] == L"--service",
          "--winget keeps the rest of the line, its own flags too");
    check(CommandLine::parse({L"--winget"}).mode == CommandLine::Mode::Winget &&
              CommandLine::parse({L"--winget"}).winget_args.empty(),
          "--winget alone reaches the mode, which prints its usage error");
    check(!CommandLine::parse({L"--service", L"--winget", L"probe"}).error.empty(),
          "--winget after another flag is an error");
}

void test_display_request() {
    using lsw::agent::system::DisplayRequest;
    using Resolution = DisplayRequest::Resolution;
    const DisplayRequest nothing{nlohmann::json::object()};
    check(nothing.scaling_percent() == 0 && !nothing.resolution().has_value(),
          "a request without fields changes nothing");
    const DisplayRequest scale{nlohmann::json{{"scaling_percent", 125}}};
    check(scale.scaling_percent() == 125 && !scale.resolution().has_value(),
          "a scale alone leaves the resolution as it is");
    const DisplayRequest size{nlohmann::json{{"width", 1201}, {"height", 841}}};
    check(size.resolution() == std::optional<Resolution>(Resolution{1201, 841}) &&
              size.scaling_percent() == 0,
          "a width and a height are a resolution, and no scale");
    check(!DisplayRequest{nlohmann::json{{"width", 1920}}}.resolution().has_value() &&
              !DisplayRequest{nlohmann::json{{"height", 1080}}}.resolution().has_value(),
          "one side alone is no resolution");
    check(
        !DisplayRequest{nlohmann::json{{"width", 0}, {"height", 1080}}}.resolution().has_value() &&
            !DisplayRequest{nlohmann::json{{"width", -5}, {"height", 1080}}}
                 .resolution()
                 .has_value() &&
            !DisplayRequest{nlohmann::json{{"width", "1920"}, {"height", 1080}}}
                 .resolution()
                 .has_value(),
        "a side that is not a positive whole number is no resolution");
    check(!DisplayRequest{nlohmann::json::array()}.resolution().has_value(),
          "parameters that are not an object ask for nothing");
    nlohmann::json reply = {{"dpi", false}};
    DisplayRequest::answer(reply, Resolution{2560, 1440});
    check(reply.value("width", 0) == 2560 && reply.value("height", 0) == 1440 &&
              reply.contains("dpi"),
          "the reply says the resolution Windows has now beside what it had");
    nlohmann::json unknown = nlohmann::json::object();
    DisplayRequest::answer(unknown, std::nullopt);
    check(!unknown.contains("width") && !unknown.contains("height"),
          "a resolution Windows did not report is left out, not zero");
}

void test_scale_steps() {
    using lsw::agent::system::ScaleSteps;
    const ScaleSteps at_100{0, 4};
    check(at_100.relative_for(120) == 1 && at_100.percent_at(1) == 125,
          "1.2 is the 125 % step, one above a 100 % recommendation");
    check(at_100.relative_for(100) == 0, "the recommended scale is no step at all");
    check(at_100.relative_for(112) == 0 && at_100.relative_for(113) == 1,
          "each percentage goes to the nearer step");
    check(at_100.relative_for(500) == 4 && at_100.percent_at(4) == 200,
          "past the display's largest step is that step");
    check(at_100.relative_for(50) == 0, "below 100 % is 100 %");

    const ScaleSteps at_150{2, 2};
    check(at_150.relative_for(120) == -1 && at_150.percent_at(-1) == 125,
          "below the recommendation is a negative step");
    check(at_150.relative_for(200) == 2, "up to the display's largest step");

    const ScaleSteps wide{0, 11};
    check(wide.relative_for(275) == 6 && wide.percent_at(6) == 250, "a tie goes down");
    check(wide.percent_at(40) == 500 && wide.percent_at(-3) == 100,
          "a step outside the display's range is its nearest end");
}

void test_document_command() {
    using lsw::agent::apps::ProgramCommand;
    const auto jar = ProgramCommand::split_for_document(L"\"C:\\Program Files\\Java\\bin\\java.exe\" -jar \"%1\" %*");
    check(jar.program == L"C:\\Program Files\\Java\\bin\\java.exe" && jar.leading_args == L"-jar" && jar.placeholder,
          "a .jar is java.exe with -jar before the document");
    const auto excel = ProgramCommand::split_for_document(L"\"C:\\Office\\EXCEL.EXE\" \"%1\"");
    check(excel.program == L"C:\\Office\\EXCEL.EXE" && excel.leading_args.empty() && excel.placeholder,
          "a program that takes the document first has no leading arguments");
    const auto plain = ProgramCommand::split_for_document(L"C:\\Windows\\notepad.exe %1");
    check(plain.program == L"C:\\Windows\\notepad.exe" && plain.leading_args.empty(), "unquoted, as notepad is");
    const auto many = ProgramCommand::split_for_document(L"\"X.exe\" /new \"C:\\a b\" /open %L /x");
    check(many.leading_args == L"/new \"C:\\a b\" /open", "quoted arguments stay whole, what follows is dropped");
    for (const wchar_t* runs : {L"\"%1\" %*", L"%1 %*", L"\"%L\"", L"\"%l\" %*"}) {
        const auto itself = ProgramCommand::split_for_document(runs);
        check(itself.runs_itself && itself.program.empty() && itself.leading_args.empty(),
              "an .exe, .bat or .cmd file, whose command is the document itself, runs itself and "
              "names no program");
    }
    check(!jar.runs_itself && !excel.runs_itself && !plain.runs_itself,
          "a named program does not run itself");
    const auto none = ProgramCommand::split_for_document(L"");
    check(none.program.empty() && !none.placeholder, "nothing in, nothing out");
}

void test_start_menu_filter() {
    using lsw::agent::apps::StartMenuEntry;
    using lsw::agent::apps::StartMenuFilter;
    const std::wstring windir = L"C:\\WINDOWS";
    const auto everything_exists = [](const std::wstring&) { return true; };
    const std::vector<StartMenuEntry> entries = {
        {L"Excel", L"C:\\Program Files\\Microsoft Office\\root\\Office16\\EXCEL.EXE", L""},
        {L"Sticky Notes (new)", L"C:\\Program Files\\Microsoft Office\\root\\Office16\\ONENOTE.EXE",
         L"/memoryWindow"},
        {L"OneNote", L"C:\\Program Files\\Microsoft Office\\root\\Office16\\onenote.exe", L""},
        {L"Blackmagic Proxy Generator Lite", L"C:\\Program Files\\Resolve\\Resolve.exe", L"-pg"},
        {L"Docs", L"https://example.com/docs", L""},
        {L"Steam", L"steam://open/main", L""},
        {L"Network", L"::{F02C1A0D-BE21-4350-88B0-7367FC96EF3C}", L""},
        {L"Computer Management", L"C:\\WINDOWS\\system32\\compmgmt.msc", L""},
        {L"Notepad", L"C:\\Windows\\System32\\notepad.exe", L""},
        {L"Uninstall Steam", L"C:\\Program Files (x86)\\Steam\\uninstall.exe", L""},
        {L"Remove Foo", L"C:\\Foo\\unins000.exe", L""},
        {L"Gone", L"C:\\Gone\\gone.exe", L""},
        {L"", L"C:\\Foo\\nameless.exe", L""},
        {L"WindowsApps lookalike", L"C:\\WINDOWSX\\tool.exe", L""},
    };
    const auto kept = StartMenuFilter::applications(
        entries, windir, [](const std::wstring& path) { return path.find(L"Gone") == std::wstring::npos; });
    std::vector<std::wstring> names;
    for (const auto& e : kept) names.push_back(e.name);
    const std::vector<std::wstring> expected = {L"Excel", L"OneNote", L"Blackmagic Proxy Generator Lite",
                                                L"WindowsApps lookalike"};
    check(names == expected,
          "programs only; URLs, shell folders, .msc, Windows' own, uninstallers and missing files go; "
          "OneNote beats the shortcut with arguments");
    check(kept.size() == 4 && kept[2].arguments == L"-pg",
          "a program with only an argument shortcut keeps its arguments");
    check(StartMenuFilter::applications(entries, windir, everything_exists).size() == 5,
          "a program that exists is kept, whatever else is");
    check(StartMenuFilter::applications({}, windir, everything_exists).empty(), "nothing in, nothing out");
    const auto first_wins = StartMenuFilter::applications(
        {{L"A", L"C:\\x\\p.exe", L"-a"}, {L"B", L"C:\\X\\P.EXE", L"-b"}}, windir, everything_exists);
    check(first_wins.size() == 2 && first_wins[0].name == L"A" && first_wins[1].name == L"B",
          "with no plain shortcut each one with arguments stays, and paths compare without case");
    const auto twins = StartMenuFilter::applications(
        {{L"A", L"C:\\x\\p.exe", L"-a"}, {L"A again", L"C:\\x\\p.exe", L"-a"}}, windir, everything_exists);
    check(twins.size() == 1, "the same arguments twice are one");
    const auto absorbed = StartMenuFilter::applications(
        {{L"A", L"C:\\x\\p.exe", L"-a"}, {L"P", L"C:\\x\\p.exe", L""}, {L"B", L"C:\\x\\p.exe", L"-b"}},
        windir, everything_exists);
    check(absorbed.size() == 1 && absorbed[0].name == L"P", "a plain shortcut absorbs those with arguments");
}

}

static void test_launch_continuation() {
    using lsw::agent::apps::LaunchContinuation;
    using C = LaunchContinuation::Candidate;
    constexpr std::uint64_t s = 1'000'000'000ULL;
    const std::wstring ff = L"c:\\program files\\mozilla firefox\\firefox.exe";
    const auto root = [&](bool own = true, std::vector<std::uint64_t> newer = {}) {
        LaunchContinuation::Root r;
        r.pid = 8772;
        r.session = 1;
        r.image_lc = ff;
        r.started = 100 * s;
        r.runs_own_executable = own;
        r.newer_launch_starts = std::move(newer);
        return r;
    };
    const auto relaunch = [&](unsigned long pid, std::uint64_t at) {
        C c;
        c.pid = pid;
        c.parent = 1656;
        c.session = 1;
        c.image_lc = ff;
        c.created = at;
        c.parent_is_explorer = true;
        return c;
    };
    const std::uint64_t soon = 100 * s + 5'000'000;
    const LaunchContinuation launch(root());
    check(launch.pick({}) == std::nullopt, "no processes, no continuation");
    check(launch.pick({relaunch(10228, soon)}) == 10228UL,
          "a same-image process started by Explorer after the launch continues it");
    check(launch.pick({relaunch(10228, 100 * s - 1)}) == std::nullopt,
          "started before the launch: no");
    check(launch.pick({relaunch(10228, 100 * s + 200'000'000ULL)}) == std::nullopt,
          "started long after the launch: no");
    C other_session = relaunch(10228, soon);
    other_session.session = 2;
    check(launch.pick({other_session}) == std::nullopt, "another session: no");
    C other_image = relaunch(10228, soon);
    other_image.image_lc = L"c:\\other.exe";
    check(launch.pick({other_image}) == std::nullopt, "another image: no");
    C owned = relaunch(10228, soon);
    owned.owned_by_other_launch = true;
    check(launch.pick({owned}) == std::nullopt, "owned by another launch: no");
    check(launch.pick({relaunch(8772, soon)}) == std::nullopt, "the root itself: no");
    check(launch.pick({relaunch(30, soon + 4'000'000), relaunch(20, soon)}) == 20UL,
          "the earliest wins");
    C jobbed = relaunch(10228, soon);
    jobbed.in_job = true;
    check(launch.pick({jobbed}) == std::nullopt, "a process in a job: no");
    C stranger = relaunch(10228, soon);
    stranger.parent_is_explorer = false;
    stranger.parent = 777;
    check(launch.pick({stranger}) == std::nullopt, "a process of an unrelated parent: no");
    stranger.parent_in_launch = true;
    check(launch.pick({stranger}) == 10228UL, "a child of a process of the launch: yes");
    stranger.parent_in_launch = false;
    stranger.parent = 8772;
    check(launch.pick({stranger}) == 10228UL, "a child of the root: yes");
    LaunchContinuation chained(root());
    stranger.parent = 10408;
    check(chained.pick({stranger}) == std::nullopt, "the child of a stranger: no");
    chained.followed(10408);
    check(chained.pick({stranger}) == 10228UL, "the child of a followed process: yes");
    const LaunchContinuation older(root(true, {100 * s + 1'000'000}));
    check(older.pick({relaunch(10228, soon)}) == std::nullopt,
          "created after a newer launch of the same image started: its");
    check(older.pick({relaunch(10228, 100 * s + 500'000)}) == 10228UL,
          "created before the newer launch started: ours");
    LaunchContinuation retry(root());
    retry.reject(10228);
    check(retry.pick({relaunch(10228, soon)}) == std::nullopt,
          "a rejected pid is not picked again");
    check(retry.pick({relaunch(10228, soon), relaunch(10300, soon + 1'000'000)}) == 10300UL,
          "polling goes on to the next candidate after a failed assign");
    check(LaunchContinuation::keep_polling(0) && LaunchContinuation::keep_polling(3000) &&
              !LaunchContinuation::keep_polling(3001),
          "polling stops at the deadline");
    check(launch.worth_following(100 * s + 100'000'000ULL), "a young launch is worth following");
    check(!launch.worth_following(100 * s + 200'000'000ULL), "an old launch is not");
    check(!LaunchContinuation(root(false)).worth_following(100 * s + 1),
          "a launch that did not run the app's own executable is not");
}

void test_task_window() {
    using lsw::agent::win::TaskWindow;
    constexpr std::uint32_t kTopmost = 0x00000008;
    const auto app = [] {
        TaskWindow facts;
        facts.visible = true;
        facts.top_level = true;
        facts.class_name = L"ApplicationFrameWindow";
        return facts;
    };
    const auto owned = [&](bool owner_shown, TaskWindow::Front front) {
        TaskWindow facts = app();
        facts.class_name = L"Click2RunSetupUIClass";
        facts.owned = true;
        facts.owner_shown = owner_shown;
        facts.front = front;
        return facts;
    };
    check(app().qualifies(), "a visible unowned application window is a task window");
    check(owned(false, TaskWindow::Front::Mine).qualifies(),
          "a window owned by a hidden window is a task window when it is the one its owner chain "
          "shows");
    check(
        owned(false, TaskWindow::Front::None).qualifies(),
        "a window owned by a hidden window is a task window when its owner chain was never active");
    check(!owned(false, TaskWindow::Front::Another).qualifies(),
          "a window owned by a hidden window is no task window while another window stands for the "
          "chain");
    check(!owned(true, TaskWindow::Front::Mine).qualifies() &&
              !owned(true, TaskWindow::Front::Another).qualifies() &&
              !owned(true, TaskWindow::Front::None).qualifies(),
          "a dialog of a shown window is no task window");
    auto asked = owned(true, TaskWindow::Front::Another);
    asked.extended_style = TaskWindow::kAppWindow;
    check(asked.qualifies(), "an owned window that asks for a taskbar button is a task window");

    auto hidden = app();
    hidden.visible = false;
    auto cloaked = app();
    cloaked.cloaked = true;
    auto child = app();
    child.top_level = false;
    check(!hidden.qualifies() && !cloaked.qualifies() && !child.qualifies(),
          "a hidden, cloaked or child window is no task window");

    auto tool = app();
    tool.extended_style = TaskWindow::kToolWindow | kTopmost;
    auto passive = app();
    passive.extended_style = TaskWindow::kNoActivate;
    check(!tool.qualifies() && !passive.qualifies(),
          "a tool window or one that never activates is no task window");
    tool.extended_style |= TaskWindow::kAppWindow;
    passive.extended_style |= TaskWindow::kAppWindow;
    check(tool.qualifies() && passive.qualifies(), "unless it asks for a taskbar button");
    check(TaskWindow::styled_as_task(0) && TaskWindow::styled_as_task(kTopmost) &&
              !TaskWindow::styled_as_task(TaskWindow::kToolWindow) &&
              !TaskWindow::styled_as_task(TaskWindow::kNoActivate) &&
              TaskWindow::styled_as_task(TaskWindow::kToolWindow | TaskWindow::kNoActivate |
                                         TaskWindow::kAppWindow),
          "the style test alone tells tool and never-activating windows apart");

    auto shell = app();
    shell.shell_window = true;
    shell.class_name = L"SomeOtherShell";
    check(!shell.qualifies(), "the shell's desktop window is no task window whatever its class");
    for (const wchar_t* name : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd",
                                L"Windows.UI.Core.CoreWindow", L"IME", L"MSCTFIME UI"}) {
        auto surface = app();
        surface.class_name = name;
        surface.extended_style = TaskWindow::kAppWindow;
        check(TaskWindow::system_surface(name) && !surface.qualifies(),
              "the desktop, the taskbars, shell-hosted core windows and input method windows are "
              "no task windows");
    }
    auto folder = app();
    folder.class_name = L"CabinetWClass";
    check(!TaskWindow::system_surface(L"CabinetWClass") &&
              !TaskWindow::system_surface(L"progman") && !TaskWindow::system_surface(L"") &&
              folder.qualifies(),
          "a folder window of the shell's process is a task window");

    auto tooltip = owned(true, TaskWindow::Front::Another);
    tooltip.class_name = L"tooltips_class32";
    tooltip.extended_style = TaskWindow::kToolWindow | kTopmost;
    auto menu = app();
    menu.class_name = L"#32768";
    menu.extended_style = TaskWindow::kToolWindow | kTopmost;
    auto dropdown = owned(true, TaskWindow::Front::Another);
    dropdown.class_name = L"Chrome_WidgetWin_2";
    check(!tooltip.qualifies() && !menu.qualifies() && !dropdown.qualifies(),
          "tooltips, menus and dropdown popups are no task windows");
    auto parked = app();
    parked.class_name = L"SvchostParkedWindow";
    check(parked.qualifies(), "a captioned unowned window parked off screen is a task window; its "
                              "place is the manager's to judge");
}

void test_window_announcements() {
    using lsw::agent::apps::WindowAnnouncements;
    using lsw::agent::win::DiscoveredWindow;
    const auto window = [](std::uintptr_t hwnd, std::uint32_t pid, bool caption,
                           std::uintptr_t owner, bool task = true) {
        DiscoveredWindow found{};
        found.hwnd = hwnd;
        found.pid = pid;
        found.owner = owner;
        found.has_caption = caption;
        found.task_window = task;
        found.exe_path = "C:\\app.exe";
        found.title = "window";
        found.client_w = 640;
        found.client_h = 480;
        found.screen_x = 10;
        found.screen_y = 20;
        found.client_x = 18;
        found.client_y = 51;
        found.foreground = true;
        found.on_screen = true;
        return found;
    };
    WindowAnnouncements announcements;
    check(announcements.collect_pending().empty(), "nothing is announced before a window appears");
    announcements.appeared(window(1, 100, true, 0));
    announcements.appeared(window(2, 200, true, 0, false));
    announcements.appeared(window(3, 300, true, 1, false));
    auto events = announcements.collect_pending();
    check(events.size() == 1 && events[0].topic == lsw::linkproto::topic::kWindowAppeared,
          "only a task window is announced");
    const auto& row = events[0].payload;
    check(row == window(1, 100, true, 0).row(),
          "the announcement is the window's list_windows row");
    for (const char* field : {"hwnd", "owner", "pid", "root_pid", "title", "exe_path", "client_w",
                              "client_h", "screen_x", "screen_y", "minimized", "maximized",
                              "has_caption", "task_window", "on_screen"}) {
        check(row.contains(field), "a window row carries every field the manager reads");
    }
    for (const char* field : {"x", "y", "width", "height", "client_x", "client_y", "foreground"}) {
        check(row.contains(field),
              "a window row carries its rectangles and whether it is in front");
    }
    check(row["x"] == 10 && row["y"] == 20 && row["width"] == 640 && row["height"] == 480,
          "a window row's rectangle is the window's visible bounds");
    check(row["client_x"] == 18 && row["client_y"] == 51 && row["foreground"] == true,
          "a window row says where its client area starts and whether it is in front");
    check(row["pid"] == 100 && row["root_pid"] == 0 && row["has_caption"] == true &&
              row["task_window"] == true && row["on_screen"] == true && row["client_w"] == 640 &&
              row["screen_y"] == 20,
          "a window row carries the window's values");
    announcements.appeared(window(4, 400, false, 9));
    events = announcements.collect_pending();
    check(events.size() == 1 && events[0].payload["has_caption"] == false &&
              events[0].payload["owner"] == 9 && events[0].payload["task_window"] == true,
          "an uncaptioned task window with an owner is announced, with its caption and owner as "
          "they are");
    check(announcements.collect_pending().empty(), "an announcement is delivered once");

    auto moved = window(1, 100, true, 0);
    moved.screen_x = 500;
    announcements.appeared(window(1, 100, true, 0));
    announcements.appeared(moved);
    events = announcements.collect_pending();
    check(events.size() == 1 && events[0].payload["screen_x"] == 500,
          "a window shown again before delivery is announced once, with its latest state");

    for (std::uintptr_t hwnd = 1; hwnd <= WindowAnnouncements::kMostPending + 5; ++hwnd) {
        announcements.appeared(window(hwnd, 100, true, 0));
    }
    events = announcements.collect_pending();
    check(events.size() == WindowAnnouncements::kMostPending &&
              events.front().payload["hwnd"] == 6 &&
              events.back().payload["hwnd"] == WindowAnnouncements::kMostPending + 5,
          "undelivered announcements are bounded and the oldest are dropped");
}

void test_pixel_rect() {
    using lsw::agent::win::PixelRect;
    const PixelRect screen{0, 0, 1920, 1080};
    check(screen.intersection({1800, 1000, 400, 300}) == PixelRect{1800, 1000, 120, 80},
          "pixel rect: an overlap is the shared part");
    check(screen.intersection({100, 100, 10, 10}) == PixelRect{100, 100, 10, 10},
          "pixel rect: a rect inside is itself");
    check(screen.intersection({1920, 0, 10, 10}).empty() &&
              screen.intersection({-10, -10, 10, 10}).empty(),
          "pixel rect: rects that only touch share nothing");
    constexpr int kMost = std::numeric_limits<int>::max();
    check(PixelRect{0, 0, kMost, kMost}.intersection({-100, -100, 200, 200}) ==
              PixelRect{0, 0, 100, 100},
          "pixel rect: the largest sizes do not overflow");
    check(PixelRect{-1920, 0, 1920, 1080}.json() ==
              nlohmann::json{{"x", -1920}, {"y", 0}, {"width", 1920}, {"height", 1080}},
          "pixel rect: the JSON names x, y, width and height");
}

void test_window_move() {
    using lsw::agent::win::PixelRect;
    using lsw::agent::win::WindowMove;
    const PixelRect now{100, 50, 800, 600};
    check(WindowMove{nlohmann::json{{"x", 10}}}.visible_from(now) == PixelRect{10, 50, 800, 600},
          "window move: the sides a move does not name keep their value");
    check(WindowMove{nlohmann::json{{"width", 1024}, {"height", 768}}}.visible_from(now) ==
              PixelRect{100, 50, 1024, 768},
          "window move: a resize keeps the position");
    check(WindowMove{nlohmann::json{{"x", -1920}, {"y", 0}, {"width", 640}, {"height", 480}}}
                  .visible_from(now) == PixelRect{-1920, 0, 640, 480},
          "window move: every side named is taken, left of the primary monitor too");
    check(refusal_of([] { (void)WindowMove{nlohmann::json{{"command", "move"}}}; }) ==
              "window_command: move needs x, y, width or height",
          "window move: a move without a side is refused");
    check(refusal_of([] { (void)WindowMove{nlohmann::json{{"width", 0}}}; }) ==
              "window_command: width must be positive",
          "window move: an empty size is refused");
    check(refusal_of([] { (void)WindowMove{nlohmann::json{{"x", "10"}}}; }) ==
              "window_command: x is not a whole number",
          "window move: a position that is not a number is refused");

    const PixelRect visible{100, 50, 800, 600};
    const PixelRect outer{93, 50, 814, 607};
    check(WindowMove::outer_for({0, 0, 1024, 768}, outer, visible) == PixelRect{-7, 0, 1038, 775},
          "window move: the invisible resize borders stay around the visible bounds");
    check(WindowMove::outer_for({5, 6, 7, 8}, visible, visible) == PixelRect{5, 6, 7, 8},
          "window move: a window without invisible borders is placed as asked");
}

void test_key_strokes() {
    using lsw::agent::win::KeyStrokes;
    using Characters = std::vector<KeyStrokes::Character>;
    const auto unit = [](std::uint16_t value) {
        return KeyStrokes::Character{{0, value, false}, {0, value, true}};
    };
    const auto key = [](std::uint16_t virtual_key) {
        return KeyStrokes::Character{{virtual_key, 0, false}, {virtual_key, 0, true}};
    };
    check(KeyStrokes::of("Hi") == Characters{unit('H'), unit('i')},
          "key strokes: a character is a press and a release of its UTF-16 unit");
    check(KeyStrokes::of("\xc3\xa9\xe2\x82\xac") == Characters{unit(0xE9), unit(0x20AC)},
          "key strokes: two- and three-byte UTF-8 are one unit each");
    check(KeyStrokes::of("\xf0\x9f\x98\x80!") ==
              Characters{
                  {{0, 0xD83D, false}, {0, 0xD83D, true}, {0, 0xDE00, false}, {0, 0xDE00, true}},
                  unit('!')},
          "key strokes: a character past the BMP is one character of its surrogate pair, high "
          "half first");
    check(KeyStrokes::of("a\nb\r\nc\rd") ==
              Characters{unit('a'), key(KeyStrokes::kReturn), unit('b'), key(KeyStrokes::kReturn),
                         unit('c'), key(KeyStrokes::kReturn), unit('d')},
          "key strokes: a line break of any kind is one Return");
    check(KeyStrokes::of("\t") == Characters{key(KeyStrokes::kTab)}, "key strokes: a tab is Tab");
    check(KeyStrokes::of(std::string{'\xff', 'a'}) == Characters{unit(0xFFFD), unit('a')},
          "key strokes: a byte that is not UTF-8 is U+FFFD, and typing goes on");
    check(KeyStrokes::of("\xe2\x82") == Characters{unit(0xFFFD), unit(0xFFFD)},
          "key strokes: a cut-off sequence is U+FFFD for each byte");
    check(KeyStrokes::of("\xc0\xaf") == Characters{unit(0xFFFD), unit(0xFFFD)} &&
              KeyStrokes::of("\xed\xa0\x80") ==
                  Characters{unit(0xFFFD), unit(0xFFFD), unit(0xFFFD)},
          "key strokes: overlong forms and encoded surrogates are not characters");
    check(KeyStrokes::of("").empty(), "key strokes: no text, no keys");
}

void test_screenshot_request() {
    using lsw::agent::system::ScreenshotRequest;
    using lsw::agent::win::ImageCodec;
    using lsw::agent::win::PixelRect;
    using Encoding = ImageCodec::Encoding;
    constexpr int kQuality = ScreenshotRequest::kDefaultQuality;
    const PixelRect desktop{-1920, 0, 3840, 1080};

    const ScreenshotRequest whole{nlohmann::json::object()};
    check(whole.window() == 0 && !whole.occluded() && !whole.cursor(),
          "screenshot: by default the desktop, from the screen, without the pointer");
    check(whole.area(desktop, 0, 0) == desktop, "screenshot: without a rect, the whole desktop");
    check(whole.encoding(3840, 1080) == Encoding{ImageCodec::Format::Png, kQuality, 3840, 1080},
          "screenshot: a PNG at the captured size by default");

    const ScreenshotRequest part{
        nlohmann::json{{"rect", {{"x", -100}, {"y", 1000}, {"width", 300}, {"height", 300}}}}};
    check(part.area(desktop, 0, 0) == PixelRect{-100, 1000, 300, 80},
          "screenshot: a rect of the desktop is in desktop pixels, clipped to the desktop");

    const PixelRect window{500, 300, 800, 600};
    const ScreenshotRequest inside{
        nlohmann::json{{"window", 4242},
                       {"rect", {{"x", 10}, {"y", 20}, {"width", 100}, {"height", 50}}},
                       {"occluded", true},
                       {"cursor", true}}};
    check(inside.window() == 4242 && inside.occluded() && inside.cursor(),
          "screenshot: the window, occluded and cursor are read");
    check(inside.area(window, window.x, window.y) == PixelRect{510, 320, 100, 50},
          "screenshot: a window's rect counts from the window's top-left");
    const ScreenshotRequest beyond{nlohmann::json{
        {"window", 1}, {"rect", {{"x", 800}, {"y", 0}, {"width", 10}, {"height", 10}}}}};
    check(beyond.area(window, window.x, window.y).empty(),
          "screenshot: a rect beside the window captures nothing");

    const ScreenshotRequest small{nlohmann::json{{"max_width", 960}, {"max_height", 960}}};
    check(small.encoding(3840, 1080) == Encoding{ImageCodec::Format::Png, kQuality, 960, 270},
          "screenshot: a downscale keeps the aspect, by the side that needs it most");
    check(small.encoding(800, 600) == Encoding{ImageCodec::Format::Png, kQuality, 800, 600},
          "screenshot: a capture is never scaled up");
    const auto tall = ScreenshotRequest{nlohmann::json{{"max_height", 100}}}.encoding(1000, 3000);
    check(tall.width == 33 && tall.height == 100, "screenshot: one limit alone scales both sides");
    const auto thin = ScreenshotRequest{nlohmann::json{{"max_width", 1}}}.encoding(1000, 10);
    check(thin.width == 1 && thin.height == 1, "screenshot: an image keeps at least one pixel");

    const auto jpeg =
        ScreenshotRequest{nlohmann::json{{"format", "jpeg"}, {"quality", 150}}}.encoding(10, 10);
    check(jpeg.format == ImageCodec::Format::Jpeg && jpeg.quality == 100,
          "screenshot: JPEG quality is at most 100");
    check(ScreenshotRequest{nlohmann::json{{"format", "jpeg"}, {"quality", 0}}}
                  .encoding(10, 10)
                  .quality == 1,
          "screenshot: JPEG quality is at least 1");

    check(refusal_of([] { (void)ScreenshotRequest{nlohmann::json{{"format", "gif"}}}; }) ==
              "screenshot: format is png or jpeg",
          "screenshot: an unknown format is refused");
    check(refusal_of([] { (void)ScreenshotRequest{nlohmann::json{{"occluded", true}}}; }) ==
              "screenshot: occluded needs a window",
          "screenshot: occluded without a window is refused");
    check(refusal_of([] {
              (void)ScreenshotRequest{nlohmann::json{{"rect", {{"x", 0}, {"width", 10}}}}};
          }) == "screenshot: rect needs a positive width and height",
          "screenshot: a rect without a size is refused");
    check(refusal_of([] { (void)ScreenshotRequest{nlohmann::json{{"window", -1}}}; }) ==
              "screenshot: window is not a window handle",
          "screenshot: a window that is not a handle is refused");
    check(refusal_of([] { (void)ScreenshotRequest{nlohmann::json{{"cursor", "yes"}}}; }) ==
              "screenshot: cursor is not true or false",
          "screenshot: a flag that is not a bool is refused");
}

void test_basic_display_adapter() {
    using lsw::agent::system::BasicDisplayPlan;
    check(BasicDisplayPlan::basic_adapter(
              L"\\\\?\\ROOT#BasicDisplay#0000#{5b45201d-f2f2-4f3b-85bb-30ff1f953599}"),
          "basic display: the root-enumerated Basic Display adapter is it");
    check(!BasicDisplayPlan::basic_adapter(L"\\\\?\\PCI#VEN_1AF4&DEV_1050&SUBSYS_11001AF4&REV_01#3&"
                                           L"267a616a&0&10#{5b45201d-f2f2-4f3b-85bb-30ff1f953599}"),
          "basic display: a PCI GPU is not");
    check(!BasicDisplayPlan::basic_adapter(L""), "basic display: an unnamed adapter is not");
}

void test_basic_display_plan() {
    using lsw::agent::system::BasicDisplayPlan;
    using Plan = BasicDisplayPlan::Plan;
    using Paths = std::vector<BasicDisplayPlan::Path>;
    check(!BasicDisplayPlan::without_basic(Paths{{false, 0, 0}}).has_value() &&
              !BasicDisplayPlan::without_basic(Paths{{false, 0, 0}, {false, 1920, 0}}).has_value(),
          "basic display: without its monitor there is nothing to do");
    check(!BasicDisplayPlan::without_basic(Paths{{true, 0, 0}}).has_value() &&
              !BasicDisplayPlan::without_basic(Paths{{true, 0, 0}, {true, 800, 0}}).has_value(),
          "basic display: its monitor alone stays on");
    check(!BasicDisplayPlan::without_basic(Paths{}).has_value(),
          "basic display: no monitor, nothing to do");
    check(BasicDisplayPlan::without_basic(Paths{{false, 0, 0}, {true, 1920, 0}}) == Plan{{0}, 0, 0},
          "basic display: beside the primary monitor it is dropped, the primary left as it is");
    check(BasicDisplayPlan::without_basic(Paths{{true, 0, 0}, {false, 800, 0}}) ==
              Plan{{1}, -800, 0},
          "basic display: when it was primary, the other monitor moves to the origin");
    check(BasicDisplayPlan::without_basic(
              Paths{{false, 2720, 0}, {true, 0, 0}, {false, 800, 0}, {true, -800, 0}}) ==
              Plan{{0, 2}, -800, 0},
          "basic display: of several monitors the one nearest the origin goes there, the others "
          "keep their places beside it");
}

void test_agent_features() {
    namespace feature = lsw::linkproto::feature;
    const nlohmann::json names = lsw::agent::system::AgentFeatures::names();
    check(names.is_array(), "features: a list");
    for (const char* name :
         {feature::kWindowFocus, feature::kWindowMove, feature::kWindowRects, feature::kTypeText,
          feature::kScreenshot, feature::kDisplayLayout, feature::kBootDisplay}) {
        check(std::count(names.begin(), names.end(), nlohmann::json(name)) == 1,
              "features: each implemented feature is listed once");
    }
}

void test_host_link_plan() {
    using lsw::agent::system::HostLinkPlan;
    using lsw::agent::system::HostLinkRepair;
    using lsw::agent::system::HostLinkState;
    using lsw::agent::system::RepairBackoff;
    using R = HostLinkRepair;
    using V = std::vector<HostLinkRepair>;

    HostLinkState healthy;
    healthy.device = HostLinkState::Device::Working;
    healthy.ipv4_bound = true;
    healthy.has_address = true;
    healthy.metric_v4 = true;
    healthy.host_route = true;
    healthy.named = true;
    check(HostLinkPlan::repairs(healthy).empty(), "host link: a healthy link needs nothing");

    HostLinkState state = healthy;
    state.device = HostLinkState::Device::Disabled;
    check(HostLinkPlan::repairs(state) == V{R::Enable}, "host link: a disabled adapter is enabled");
    state.device = HostLinkState::Device::Absent;
    check(HostLinkPlan::repairs(state) == V{R::Rescan},
          "host link: an uninstalled adapter is found again");
    state.device = HostLinkState::Device::Failing;
    check(HostLinkPlan::repairs(state) == V{R::Rescan},
          "host link: an adapter that fails to start is retried");
    state.device = HostLinkState::Device::NoDriver;
    check(HostLinkPlan::repairs(state) == V{R::InstallDriver},
          "host link: a driverless adapter gets its driver");
    state.firewall = false;
    check(HostLinkPlan::repairs(state) == V{R::Firewall, R::InstallDriver},
          "host link: the firewall is repaired whatever the adapter's state");

    state = healthy;
    state.ipv4_bound = false;
    state.metric_v4 = false;
    state.named = false;
    check(HostLinkPlan::repairs(state) == V{R::BindIpv4},
          "host link: IPv4 is bound before anything that needs it");

    state = healthy;
    state.dhcp = false;
    state.has_address = false;
    state.host_route = false;
    check(HostLinkPlan::repairs(state) == V{R::RestoreDhcp},
          "host link: a static address off the host network goes back to DHCP, with no route yet");
    state.has_address = true;
    check(HostLinkPlan::repairs(state) == V{R::HostRoute},
          "host link: a static address on the host network is kept");

    state = healthy;
    state.has_address = false;
    state.host_route = false;
    check(HostLinkPlan::repairs(state).empty(),
          "host link: an address still coming from DHCP is waited for");

    state = healthy;
    state.ghosts = true;
    state.metric_v6 = false;
    state.named = false;
    check(HostLinkPlan::repairs(state) == V{R::RemoveGhosts, R::Metric, R::Name},
          "host link: leftovers, an IPv6 metric and the name are fixed together");

    const auto t0 = RepairBackoff::Time{} + std::chrono::hours{1};
    RepairBackoff backoff;
    backoff.observe({R::Enable, R::Metric}, t0);
    check(backoff.due(R::Metric, t0), "host link: setting the metric is done at once");
    check(!backoff.due(R::Enable, t0 + RepairBackoff::kConfirm - std::chrono::seconds{1}),
          "host link: enabling waits until the state has lasted");
    check(backoff.next_due() == t0, "host link: the soonest repair sets the next wake");
    backoff.tried(R::Metric, t0);
    check(backoff.next_due() == t0 + RepairBackoff::kRetry[0],
          "host link: the next wake is the soonest retry or confirmation");
    check(backoff.due(R::Enable, t0 + RepairBackoff::kConfirm),
          "host link: a lasting state is repaired");

    auto at = t0 + RepairBackoff::kConfirm;
    backoff.observe({R::Enable}, at);
    const std::size_t rounds = RepairBackoff::kRetry.size() + 2;
    for (std::size_t i = 0; i < rounds; ++i) {
        check(backoff.due(R::Enable, at), "host link: a repair is due again after its wait");
        backoff.tried(R::Enable, at);
        const auto gap = RepairBackoff::kRetry[std::min(i, RepairBackoff::kRetry.size() - 1)];
        check(!backoff.due(R::Enable, at + gap - std::chrono::seconds{1}),
              "host link: repeated repairs back off");
        at += gap;
        backoff.observe({R::Enable}, at);
    }
    check(backoff.attempts(R::Enable) == static_cast<int>(rounds),
          "host link: attempts are counted while the problem lasts");
    backoff.observe({}, at);
    check(backoff.attempts(R::Enable) == 0 && !backoff.next_due().has_value(),
          "host link: a fixed problem forgets its backoff");
    backoff.observe({R::Enable}, at);
    check(!backoff.due(R::Enable, at), "host link: a problem that comes back is confirmed again");
}

int main() {
    test_launch_continuation();
    test_base64_vectors();
    test_base64_binary();
    test_url_file_name();
    test_job_ids_unique();
    test_wide_string_case();
    test_wide_string_affixes();
    test_wide_string_parent_dir();
    test_params_refusals();
    test_params_values();
    test_selector_default();
    test_selector_helpers_and_gate();
    test_routing_requested();
    test_routing_sub_ids();
    test_pipe_codec();
    test_pending_calls();
    test_command_line();
    test_scale_steps();
    test_display_request();
    test_start_menu_filter();
    test_document_command();
    test_task_window();
    test_window_announcements();
    test_pixel_rect();
    test_window_move();
    test_key_strokes();
    test_screenshot_request();
    test_basic_display_adapter();
    test_basic_display_plan();
    test_agent_features();
    test_host_link_plan();
    std::printf("agent logic: %d checks passed\n", g_checks);
    return 0;
}
