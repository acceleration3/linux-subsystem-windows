#include "lsw/agent/pkg/package_service.hpp"

#include "lsw/agent/core/paths.hpp"
#include "lsw/agent/install/directory_maker.hpp"
#include "lsw/agent/log.hpp"
#include "lsw/agent/pkg/bootstrap_script.hpp"
#include "lsw/agent/pkg/byte_rate.hpp"
#include "lsw/agent/pkg/self_guard.hpp"
#include "lsw/agent/pkg/winget_command.hpp"
#include "lsw/agent/pkg/winget_exit.hpp"
#include "lsw/agent/pkg/winget_output.hpp"
#include "lsw/agent/pkg/winget_runner.hpp"
#include "lsw/agent/pkg/winget_stream.hpp"
#include "lsw/agent/pkg/winget_table.hpp"
#include "lsw/agent/util/powershell_command.hpp"
#include "lsw/agent/util/text_encoding.hpp"
#include "lsw/agent/win/error_text.hpp"
#include "lsw/agent/win/process_info.hpp"
#include "lsw/agent/win/reg_key.hpp"
#include "lsw/agent/win/run_as.hpp"
#include "lsw/linkproto/commands.hpp"
#include "lsw/winget/mode.hpp"

// clang-format off
#include <windows.h>
// clang-format on

#include <algorithm>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <future>
#include <sstream>
#include <stdexcept>
#include <vector>

namespace lsw::agent::pkg {

namespace {

constexpr auto kProgressEvery = std::chrono::milliseconds(250);
constexpr std::size_t kMostQueuedEvents = 256;
constexpr std::size_t kMostLogChunk = 64 * 1024;
constexpr int kDefaultCount = 50;
constexpr int kMostCount = 1000;
constexpr int kLeastMajor = 1;
constexpr int kLeastMinor = 6;
constexpr int kPinMissing = static_cast<int>(0x8A150063U);
constexpr int kVersionFormat = 1;
// How long lsw-agent --winget has to cancel winget's operation before its tree is ended.
constexpr unsigned long kApiStopGraceMs = 15000;

std::string now_iso() {
    SYSTEMTIME t{};
    ::GetSystemTime(&t);
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "%04u-%02u-%02uT%02u:%02u:%02uZ", t.wYear, t.wMonth,
                  t.wDay, t.wHour, t.wMinute, t.wSecond);
    return buffer;
}

std::optional<std::string> utc_from_local(const LocalStamp& s) {
    SYSTEMTIME local{};
    local.wYear = static_cast<WORD>(s.year);
    local.wMonth = static_cast<WORD>(s.month);
    local.wDay = static_cast<WORD>(s.day);
    local.wHour = static_cast<WORD>(s.hour);
    local.wMinute = static_cast<WORD>(s.minute);
    local.wSecond = static_cast<WORD>(s.second);
    SYSTEMTIME utc{};
    if (::TzSpecificLocalTimeToSystemTime(nullptr, &local, &utc) == FALSE) {
        return std::nullopt;
    }
    char buffer[32] = {};
    std::snprintf(buffer, sizeof(buffer), "%04u-%02u-%02uT%02u:%02u:%02uZ", utc.wYear, utc.wMonth,
                  utc.wDay, utc.wHour, utc.wMinute, utc.wSecond);
    return std::string{buffer};
}

std::wstring wide(const std::string& s) {
    return util::TextEncoding::to_wide(s);
}

std::optional<std::string> optional_param(const nlohmann::json& params, const char* key) {
    const auto it = params.find(key);
    if (it == params.end() || it->is_null()) {
        return std::nullopt;
    }
    if (!it->is_string()) {
        throw std::invalid_argument(std::string{key} + " must be a string");
    }
    if (it->get<std::string>().empty()) {
        return std::nullopt;
    }
    return it->get<std::string>();
}

std::string required(const nlohmann::json& params, const char* key, const char* cmd) {
    auto v = optional_param(params, key);
    if (!v) {
        throw std::invalid_argument(std::string{cmd} + ": missing " + key);
    }
    return *v;
}

std::optional<std::string> source_param(const nlohmann::json& params) {
    auto source = optional_param(params, "source");
    if (source && *source != "winget" && *source != "msstore") {
        throw std::invalid_argument("source must be winget or msstore");
    }
    return source;
}

bool bool_param(const nlohmann::json& params, const char* key) {
    const auto it = params.find(key);
    return it != params.end() && it->is_boolean() && it->get<bool>();
}

nlohmann::json optional_json(const std::optional<std::string>& v) {
    return v ? nlohmann::json(*v) : nlohmann::json(nullptr);
}

nlohmann::json pin_json(const std::vector<PinEntry>& pins, const std::string& id) {
    for (const auto& p : pins) {
        if (WingetTable::iequals(p.id, id)) {
            return {{"version", p.pinned_version.empty() ? nlohmann::json(nullptr)
                                                         : nlohmann::json(p.pinned_version)}};
        }
    }
    return nullptr;
}

std::string first_line(const std::string& output) {
    for (const auto& line : WingetTable::lines(output)) {
        const std::string t = WingetTable::trim(line);
        if (!t.empty() && !WingetStream::noise(t)) {
            return t;
        }
    }
    return {};
}

[[noreturn]] void fail(const char* cmd, const RunResult& r) {
    if (!r.ran) {
        throw std::runtime_error(std::string{cmd} + ": " + r.error);
    }
    if (!r.error.empty()) {
        throw std::runtime_error(std::string{cmd} + ": winget " + r.error);
    }
    const auto verdict = WingetExit::classify(r.exit_code, r.output, Action::Install, {});
    std::string text = verdict.message.value_or("winget failed");
    const std::string said = first_line(r.output);
    if (!said.empty()) {
        text += ": " + said;
    }
    throw std::runtime_error(std::string{cmd} + ": " + text);
}

void ensure_dir(const std::wstring& dir) {
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::path{dir}, ec);
}

void append_file(const std::wstring& path, std::string_view text) {
    if (text.empty()) {
        return;
    }
    std::ofstream out(std::filesystem::path{path}, std::ios::binary | std::ios::app);
    out.write(text.data(), static_cast<std::streamsize>(text.size()));
}

struct ArpEntry {
    std::string name;
    std::string publisher;
};

std::optional<ArpEntry> arp_entry(const std::string& id, const win::RunAs& as) {
    // winget's ARP ids: ARP\<Machine|User>\<X64|X86|Arm64|...>\<uninstall key name>
    std::vector<std::string> parts;
    std::size_t start = 0;
    for (int i = 0; i < 3; ++i) {
        const auto slash = id.find('\\', start);
        if (slash == std::string::npos) {
            return std::nullopt;
        }
        parts.push_back(id.substr(start, slash - start));
        start = slash + 1;
    }
    if (!WingetTable::iequals(parts[0], "ARP")) {
        return std::nullopt;
    }
    const std::wstring key_name = wide(id.substr(start));
    const bool user = WingetTable::iequals(parts[1], "User");
    const REGSAM view = WingetTable::iequals(parts[2], "X86") ? KEY_WOW64_32KEY : KEY_WOW64_64KEY;
    const std::wstring path =
        (user ? as.sid() + L"\\" : std::wstring{}) +
        L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\" + key_name;
    const auto key = win::RegKey::open(user ? HKEY_USERS : HKEY_LOCAL_MACHINE, path.c_str(),
                                       KEY_READ | view);
    if (!key) {
        return std::nullopt;
    }
    ArpEntry e;
    e.name = util::TextEncoding::to_utf8(key->read_string(L"DisplayName").value_or(L""));
    e.publisher = util::TextEncoding::to_utf8(key->read_string(L"Publisher").value_or(L""));
    return e;
}

}

class PackageEvents {
public:
    struct Queue {
        std::mutex mu;
        std::deque<rpc::Event> events;
    };

    void publish(const nlohmann::json& job) {
        const std::lock_guard lock(mu_);
        queues_.erase(std::remove_if(queues_.begin(), queues_.end(),
                                     [](const std::weak_ptr<Queue>& q) { return q.expired(); }),
                      queues_.end());
        for (const auto& weak : queues_) {
            if (const auto q = weak.lock()) {
                const std::lock_guard qlock(q->mu);
                if (q->events.size() >= kMostQueuedEvents) {
                    q->events.pop_front();
                }
                q->events.emplace_back(linkproto::topic::kPkgJob, job);
            }
        }
    }

    std::shared_ptr<Queue> add() {
        auto q = std::make_shared<Queue>();
        const std::lock_guard lock(mu_);
        queues_.push_back(q);
        return q;
    }


private:
    std::mutex mu_;
    std::vector<std::weak_ptr<Queue>> queues_;
};

namespace {

class Subscription final : public rpc::EventSource {
public:
    explicit Subscription(std::shared_ptr<PackageEvents::Queue> queue) : queue_(std::move(queue)) {}

    std::vector<rpc::Event> collect_pending() override {
        const std::lock_guard lock(queue_->mu);
        batch_.assign(std::make_move_iterator(queue_->events.begin()),
                      std::make_move_iterator(queue_->events.end()));
        queue_->events.clear();
        return batch_;
    }

    void undeliverable(std::size_t first_undelivered) override {
        const std::lock_guard lock(queue_->mu);
        for (std::size_t i = batch_.size(); i > first_undelivered; --i) {
            queue_->events.push_front(std::move(batch_[i - 1]));
        }
        batch_.clear();
    }

private:
    std::shared_ptr<PackageEvents::Queue> queue_;
    std::vector<rpc::Event> batch_;
};

}

PackageService::PackageService()
    : events_(std::make_shared<PackageEvents>()), book_([] { return now_iso(); }) {}

PackageService::~PackageService() {
    stop();
}

std::wstring PackageService::root() {
    return core::Paths::root() + L"\\packages";
}

std::wstring PackageService::log_path(const std::string& job, std::size_t item) {
    return root() + L"\\" + wide(job) + L"\\" + std::to_wstring(item) + L".log";
}

void PackageService::start(Identity identity) {
    {
        const std::lock_guard lock(mu_);
        if (started_) {
            return;
        }
        identity_ = std::move(identity);
        started_ = true;
    }
    load();
    worker_ = std::thread([this] { run(); });
}

void PackageService::stop() {
    {
        const std::lock_guard lock(mu_);
        stopping_ = true;
        if (running_) {
            running_->cancel->raise();
        }
    }
    wake_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

std::unique_ptr<rpc::EventSource> PackageService::subscribe() {
    return std::make_unique<Subscription>(events_->add());
}

win::RunAs PackageService::user(bool elevated) const {
    if (!identity_) {
        throw std::runtime_error("packages are served by the agent service only");
    }
    return identity_(elevated);
}

std::wstring PackageService::winget_for(const win::RunAs& as) const {
    const auto exe = WingetRunner::locate(as);
    if (!exe) {
        throw std::runtime_error("winget is not installed for " + as.account() +
                                 " (App Installer is missing)");
    }
    return *exe;
}

std::optional<std::wstring> PackageService::api_exe() {
    const std::wstring& self = win::ProcessInfo::self_path();
    const auto slash = self.find_last_of(L"\\/");
    if (self.empty() || slash == std::wstring::npos) {
        return std::nullopt;
    }
    const std::wstring metadata = self.substr(0, slash + 1) + winget::WingetMode::kMetadataFile;
    if (::GetFileAttributesW(metadata.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return std::nullopt;
    }
    return self;
}

namespace {

std::wstring api_command_line(const std::wstring& exe, const std::vector<std::string>& args) {
    WingetCommand::Args all{"--winget"};
    all.insert(all.end(), args.begin(), args.end());
    return wide(WingetCommand::command_line(util::TextEncoding::to_utf8(exe), all));
}

std::string api_shown(const std::vector<std::string>& args) {
    WingetCommand::Args all{"--winget"};
    all.insert(all.end(), args.begin(), args.end());
    return WingetCommand::command_line("lsw-agent", all);
}

}

std::optional<std::vector<ApiPackage>> PackageService::api_read(const win::RunAs& as,
                                                                const std::vector<std::string>& args) {
    const auto exe = api_exe();
    if (!exe) {
        return std::nullopt;
    }
    const auto r = WingetRunner::capture(as, api_command_line(*exe, args));
    WingetApiReader reader;
    reader.feed(r.output);
    reader.finish();
    if (WingetApi::read_falls_back(r.ran, r.exit_code, reader)) {
        const auto& e = reader.error();
        LSW_AGENT_INFO("pkg: {} got no answer from winget's COM API ({}); asking winget.exe",
                       api_shown(args),
                       !r.ran ? r.error
                              : "exit code " + std::to_string(r.exit_code) +
                                    (e ? ", " + e->stage + ": " + e->message : std::string{}));
        return std::nullopt;
    }
    LSW_AGENT_DEBUG("pkg: {}: {} package(s) from winget's COM API {}", api_shown(args),
                    reader.packages().size(), reader.api_version());
    return reader.packages();
}

bool PackageService::pinned(const std::string& id, const win::RunAs& as) {
    const auto exe = WingetRunner::locate(as);
    if (!exe) {
        return false;
    }
    const auto r = WingetRunner::capture(
        as, wide(WingetCommand::command_line(util::TextEncoding::to_utf8(*exe), WingetCommand::pins())));
    for (const auto& p : WingetOutput::pins(r.output)) {
        if (WingetTable::iequals(p.id, id)) {
            return true;
        }
    }
    return false;
}

std::optional<std::string> PackageService::installed_scope(const std::string& id, const win::RunAs& as) {
    if (const auto any = api_read(as, WingetApi::list_id_args(id, std::nullopt))) {
        if (auto scope = WingetApi::installed_scope(*any, id)) {
            return scope;
        }
        if (const auto mine = api_read(as, WingetApi::list_id_args(id, std::string{"user"}))) {
            return WingetApi::installed_scope(*mine, id, std::string{"user"});
        }
    }
    const auto exe = WingetRunner::locate(as);
    if (!exe) {
        return std::nullopt;
    }
    const auto r = WingetRunner::capture(
        as, wide(WingetCommand::command_line(util::TextEncoding::to_utf8(*exe),
                                             WingetCommand::list(id, false, std::string{"user"}))));
    for (const auto& e : WingetOutput::installed(r.output)) {
        if (WingetTable::iequals(e.id, id)) {
            return std::string{"user"};
        }
    }
    return std::nullopt;
}

void PackageService::load() {
    const std::wstring dir = root();
    ensure_dir(dir);
    const std::filesystem::path file = std::filesystem::path{dir} / L"jobs.json";
    std::error_code ec;
    nlohmann::json saved = nlohmann::json::object();
    if (std::filesystem::exists(file, ec)) {
        std::string problem;
        try {
            std::ifstream in(file, std::ios::binary);
            saved = nlohmann::json::parse(in);
            if (!saved.is_object()) {
                problem = "not a JSON object";
            }
        } catch (const std::exception& e) {
            problem = e.what();
        }
        if (!problem.empty()) {
            saved = nlohmann::json::object();
            std::string stamp;
            for (const char c : now_iso()) {
                if (c >= '0' && c <= '9') {
                    stamp.push_back(c);
                }
            }
            const std::filesystem::path aside =
                std::filesystem::path{dir} / (L"jobs.json.corrupt-" + wide(stamp));
            std::filesystem::rename(file, aside, ec);
            LSW_AGENT_WARN("pkg: {} is unreadable ({}); moved it aside and starting fresh",
                           file.wstring(), problem);
        }
    }
    const std::lock_guard lock(mu_);
    if (const auto v = saved.find("version");
        v != saved.end() && v->is_number_integer() && v->get<long long>() > kVersionFormat) {
        LSW_AGENT_WARN("pkg: jobs.json has format {} (this agent writes {}); reading what it knows",
                       v->get<long long>(), kVersionFormat);
    }
    try {
        book_.load(saved);
    } catch (const std::exception& e) {
        LSW_AGENT_WARN("pkg: jobs.json does not read as jobs ({}); starting fresh", e.what());
        book_.load(nlohmann::json::object());
    }
    const auto recovered = book_.recover();
    if (!recovered.empty()) {
        LSW_AGENT_INFO("pkg: {} job(s) were running when the agent stopped; marked failed",
                       recovered.size());
    }
    (void)book_.prune();
    // Logs of jobs no longer listed (pruned, or lost with an unreadable jobs.json).
    for (const auto& entry : std::filesystem::directory_iterator{dir, ec}) {
        const std::string name = util::TextEncoding::to_utf8(entry.path().filename().wstring());
        if (entry.is_directory(ec) && name.rfind("pkg-", 0) == 0 && book_.find(name) == nullptr) {
            std::filesystem::remove_all(entry.path(), ec);
        }
    }
    save_locked();
}

void PackageService::save_locked() {
    const std::wstring dir = root();
    ensure_dir(dir);
    const std::wstring file = dir + L"\\jobs.json";
    const std::wstring temp = file + L".tmp";
    {
        std::ofstream out(std::filesystem::path{temp}, std::ios::binary | std::ios::trunc);
        out << book_.save().dump(1);
        if (!out) {
            LSW_AGENT_WARN("pkg: cannot write {}", temp);
            return;
        }
    }
    if (::MoveFileExW(temp.c_str(), file.c_str(),
                      MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) == FALSE) {
        LSW_AGENT_WARN("pkg: cannot replace {}: {}", file, win::ErrorText::last_error());
    }
}

void PackageService::publish_locked(const std::string& job, bool progress_only) {
    const PackageJob* j = book_.find(job);
    if (j == nullptr) {
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    auto& last = last_progress_[job];
    if (progress_only && now - last < kProgressEvery) {
        return;
    }
    last = now;
    events_->publish(j->to_json());
}

void PackageService::finish_job_locked(const std::string& job) {
    const PackageJob* j = book_.find(job);
    if (j == nullptr || !j->done()) {
        return;
    }
    last_progress_.erase(job);
    std::error_code ec;
    for (const auto& old : book_.prune()) {
        std::filesystem::remove_all(std::filesystem::path{root()} / wide(old), ec);
    }
}

void PackageService::change(const std::string& job, std::size_t item,
                            const std::function<void(PackageItem&)>& edit, bool progress_only) {
    const std::lock_guard lock(mu_);
    if (!book_.update(job, item, edit)) {
        return;
    }
    if (!progress_only) {
        save_locked();
    }
    publish_locked(job, progress_only);
    finish_job_locked(job);
}

void PackageService::run() {
    for (;;) {
        std::pair<std::string, std::size_t> next;
        {
            std::unique_lock lock(mu_);
            wake_.wait(lock, [&] { return stopping_ || book_.next_item().has_value(); });
            if (stopping_) {
                return;
            }
            next = *book_.next_item();
        }
        try {
            run_item(next.first, next.second);
        } catch (const std::exception& e) {
            LSW_AGENT_ERROR("pkg: job {} item {} threw: {}", next.first, next.second, e.what());
            change(next.first, next.second, [&](PackageItem& i) {
                i.state = ItemState::Failed;
                i.message = e.what();
                i.reason = reason::kStartFailed;
            });
        }
        const std::lock_guard lock(mu_);
        running_.reset();
    }
}

std::optional<std::string> PackageService::refusal(const PackageItem& item, const win::RunAs& as) {
    if (item.action != Action::Uninstall) {
        return std::nullopt;
    }
    std::string name;
    std::string publisher;
    if (const auto arp = arp_entry(item.id, as)) {
        name = arp->name;
        publisher = arp->publisher;
    } else if (const auto exe = WingetRunner::locate(as)) {
        const auto r = WingetRunner::capture(
            as, wide(WingetCommand::command_line(util::TextEncoding::to_utf8(*exe),
                                                 WingetCommand::list(item.id, false))));
        for (const auto& e : WingetOutput::installed(r.output)) {
            if (WingetTable::iequals(e.id, item.id)) {
                name = e.name;
            }
        }
    }
    return SelfGuard::refusal(item.id, name, publisher);
}

void PackageService::expand_upgrades(const std::string& job, std::size_t item,
                                     const win::RunAs& as) {
    const std::wstring exe = winget_for(as);
    std::vector<PackageItem> items;
    // The API serves the user unelevated, whatever the job runs as; it sees the same packages.
    std::optional<std::vector<ApiPackage>> api;
    try {
        api = api_read(as.elevated() ? user(false) : as, WingetApi::list_args(true));
    } catch (const std::exception& e) {
        LSW_AGENT_DEBUG("pkg: no unelevated user for winget's COM API: {}", e.what());
    }
    if (api) {
        for (const auto& p : *api) {
            if (!p.update_available || p.source.empty()) {
                continue;
            }
            PackageItem one;
            one.id = p.id;
            one.name = p.name;
            one.action = Action::Upgrade;
            one.source = p.source;
            if (p.scope == "user" || p.scope == "machine") {
                one.scope = p.scope;
            }
            items.push_back(std::move(one));
        }
    }
    const auto r = api ? RunResult{true, false, 0, {}, {}}
                       : WingetRunner::capture(
                             as, wide(WingetCommand::command_line(util::TextEncoding::to_utf8(exe),
                                                                  WingetCommand::list(std::nullopt, true))));
    if (!r.ran || (r.exit_code != 0 && r.exit_code != WingetOutput::kNoPackagesFound)) {
        fail("upgrade", r);
    }
    for (const auto& e : WingetOutput::installed(r.output)) {
        if (!e.available || e.source.empty()) {
            continue;
        }
        PackageItem p;
        p.id = e.id;
        p.name = e.name;
        p.action = Action::Upgrade;
        p.source = e.source;
        items.push_back(std::move(p));
    }
    const std::lock_guard lock(mu_);
    if (items.empty()) {
        (void)book_.update(job, item, [](PackageItem& i) {
            i.state = ItemState::Done;
            i.message = "everything is up to date";
            i.reason = reason::kUpToDate;
        });
    } else {
        LSW_AGENT_INFO("pkg: job {} upgrades {} package(s)", job, items.size());
        book_.expand(job, item, std::move(items));
    }
    save_locked();
    publish_locked(job, false);
    finish_job_locked(job);
}

void PackageService::run_item(const std::string& job, std::size_t index) {
    PackageItem item;
    std::optional<std::string> scope;
    bool interactive = false;
    auto cancel = std::make_shared<CancelSignal>();
    {
        const std::lock_guard lock(mu_);
        const PackageJob* j = book_.find(job);
        if (j == nullptr || index >= j->items.size()) {
            return;
        }
        item = j->items[index];
        scope = j->scope;
        interactive = j->interactive;
        running_ = Running{job, index, cancel};
    }
    const bool bootstrap = item.kind == "bootstrap";
    if (!bootstrap) {
        const auto job_scope = scope;
        scope = WingetApi::run_scope(scope, item, [&]() -> std::optional<std::string> {
            try {
                return installed_scope(item.id, user(false));
            } catch (const std::exception& e) {
                LSW_AGENT_DEBUG("pkg: no unelevated user to find {}'s scope: {}", item.id, e.what());
                return std::nullopt;
            }
        });
        if (!job_scope && scope && !item.scope) {
            LSW_AGENT_INFO("pkg: job {} item {}: {} is installed in {} scope; {} runs there", job, index,
                           item.id, *scope, action_name(item.action));
            change(job, index, [&](PackageItem& i) { i.scope = scope; });
        }
    }
    const bool elevated = !bootstrap && scope != std::optional<std::string>{"user"};
    const auto give_up = [&](const std::string& message, const char* why) {
        change(job, index, [&](PackageItem& i) {
            i.state = ItemState::Failed;
            i.message = message;
            i.reason = why;
        });
    };
    std::optional<win::RunAs> who;
    try {
        who = user(elevated);
    } catch (const std::exception& e) {
        give_up(e.what(), reason::kNoUser);
        return;
    }
    const win::RunAs& as = *who;
    if (!bootstrap && !WingetRunner::locate(as)) {
        give_up("winget is not installed for " + as.account() + " (App Installer is missing)",
                reason::kWingetMissing);
        return;
    }

    if (item.id == "*" && item.action == Action::Upgrade) {
        expand_upgrades(job, index, as);
        return;
    }
    if (const auto refused = refusal(item, as)) {
        change(job, index, [&](PackageItem& i) {
            i.state = ItemState::Failed;
            i.message = *refused;
            i.reason = reason::kSelfGuard;
        });
        return;
    }

    if (!bootstrap) {
        const auto exe = api_exe();
        const bool is_pinned = exe && item.action != Action::Uninstall && scope == std::optional<std::string>{"user"} &&
                               pinned(item.id, as);
        const auto route = WingetApi::route(item, scope, exe.has_value(), is_pinned);
        if (route.api) {
            if (run_item_api(job, index, item, scope, interactive, as, *cancel, *exe)) {
                return;
            }
        } else {
            LSW_AGENT_DEBUG("pkg: job {} item {} runs winget.exe: {}", job, index, route.why);
        }
    }

    std::wstring command_line;
    if (bootstrap) {
        command_line = util::PowerShellCommand::encoded(BootstrapScript::text());
    } else {
        const std::wstring exe = winget_for(as);
        command_line = wide(WingetCommand::command_line(util::TextEncoding::to_utf8(exe),
                                                        WingetCommand::item(item, scope, interactive)));
    }
    const std::wstring log = log_path(job, index);
    ensure_dir(std::filesystem::path{log}.parent_path().wstring());
    append_file(log, "> " + (bootstrap ? std::string{"install App Installer (winget) from GitHub"}
                                       : WingetCommand::command_line(
                                             "winget", WingetCommand::item(item, scope, interactive))) +
                         "\n");
    LSW_AGENT_INFO("pkg: job {} item {}: {} {} as {}", job, index, action_name(item.action),
                   item.id, as.describe());

    change(job, index, [&](PackageItem& i) {
        i.state = item.action == Action::Uninstall || bootstrap ? ItemState::Installing
                                                                : ItemState::Downloading;
    });

    WingetStream stream{item.id};
    ByteRate rate;
    const auto started_ms = ::GetTickCount64();
    std::string all_output;
    std::mutex stream_mu;
    // At trace level the pseudo console's bytes are kept as they came, for when winget's
    // output changes shape.
    const bool keep_raw = log::enabled(log::Level::Trace);
    const std::wstring raw = log.substr(0, log.size() - 4) + L".raw";
    const auto on_output = [&](std::string_view bytes) {
        const std::lock_guard lock(stream_mu);
        if (keep_raw) {
            append_file(raw, bytes);
        }
        const std::string lines = stream.feed(bytes);
        all_output += lines;
        append_file(log, lines);
        if (!stream.take_changed()) {
            return;
        }
        const bool phase_change = stream.phase() == WingetStream::Phase::Installing;
        change(
            job, index,
            [&](PackageItem& i) {
                if (!stream.name().empty()) {
                    i.name = stream.name();
                }
                if (!stream.version().empty() && !i.version) {
                    i.version = stream.version();
                }
                if (stream.bytes()) {
                    i.bytes = stream.bytes();
                    i.total_bytes = stream.total_bytes();
                    rate.sample(::GetTickCount64() - started_ms, *stream.bytes());
                    if (i.state == ItemState::Downloading) {
                        i.bytes_per_second = rate.per_second();
                    }
                }
                if (phase_change && i.state != ItemState::Installing) {
                    i.state = ItemState::Installing;
                }
            },
            !phase_change);
    };
    const RunResult r = WingetRunner::stream(as, command_line, on_output, *cancel, !bootstrap);
    {
        const std::lock_guard lock(stream_mu);
        const std::string rest = stream.finish();
        all_output += rest;
        append_file(log, rest);
    }

    {
        const std::lock_guard lock(mu_);
        if (stopping_) {
            LSW_AGENT_INFO("pkg: job {} item {} stopped with the agent", job, index);
            return;
        }
    }
    if (!r.ran) {
        append_file(log, r.error + "\n");
        change(job, index, [&](PackageItem& i) {
            i.state = ItemState::Failed;
            i.message = r.error;
            i.reason = reason::kStartFailed;
        });
        return;
    }
    ExitVerdict verdict = WingetExit::classify(r.exit_code, all_output, item.action, as.account());
    if (r.cancelled) {
        verdict.state = ItemState::Cancelled;
        verdict.message = "cancelled";
        verdict.reason = reason::kCancelled;
    }
    append_file(log, "> exit code " + std::to_string(r.exit_code) +
                         (verdict.hresult ? " (" + *verdict.hresult + ")" : std::string{}) + ": " +
                         std::string{state_name(verdict.state)} +
                         (verdict.message ? ", " + *verdict.message : std::string{}) + "\n");
    LSW_AGENT_INFO("pkg: job {} item {} ended {} exit={}", job, index, state_name(verdict.state),
                   r.exit_code);
    change(job, index, [&](PackageItem& i) {
        i.state = verdict.state;
        i.message = verdict.message;
        i.reason = verdict.reason;
        i.exit_code = r.exit_code;
        i.hresult = verdict.hresult;
        if (!stream.name().empty()) {
            i.name = stream.name();
        }
    });
}

bool PackageService::run_item_api(const std::string& job, std::size_t index, const PackageItem& item,
                                  const std::optional<std::string>& scope, bool interactive,
                                  const win::RunAs& as, const CancelSignal& cancel,
                                  const std::wstring& exe) {
    const auto args = WingetApi::item_args(item, scope, interactive);
    const std::wstring log = log_path(job, index);
    ensure_dir(std::filesystem::path{log}.parent_path().wstring());
    append_file(log, "> " + api_shown(args) + "\n");
    LSW_AGENT_INFO("pkg: job {} item {}: {} {} through winget's COM API as {}", job, index,
                   action_name(item.action), item.id, as.describe());
    change(job, index, [&](PackageItem& i) {
        i.state = item.action == Action::Uninstall ? ItemState::Installing : ItemState::Downloading;
    });

    ByteRate rate;
    const auto started_ms = ::GetTickCount64();
    std::mutex reader_mu;
    bool named = false;
    ItemState shown = item.action == Action::Uninstall ? ItemState::Installing : ItemState::Downloading;
    WingetApiReader reader{[&](const ApiProgress& p) {
        auto state = WingetApi::progress_state(p);
        // Never back from installing to downloading.
        if (state && (*state == shown || shown == ItemState::Installing)) {
            state.reset();
        }
        if (state) {
            shown = *state;
        }
        change(
            job, index,
            [&](PackageItem& i) {
                if (state) {
                    i.state = *state;
                }
                if (p.total && *p.total > 0) {
                    i.bytes = p.bytes.value_or(0);
                    i.total_bytes = p.total;
                    rate.sample(::GetTickCount64() - started_ms, *i.bytes);
                    if (i.state == ItemState::Downloading) {
                        i.bytes_per_second = rate.per_second();
                    }
                }
            },
            // A new state is saved and sent at once; bytes go out at most every 250 ms.
            !state.has_value());
    }};
    const auto on_output = [&](std::string_view bytes) {
        const std::lock_guard lock(reader_mu);
        reader.feed(bytes);
        append_file(log, reader.take_log());
        if (!named && !reader.packages().empty()) {
            named = true;
            const ApiPackage& found = reader.packages().front();
            change(
                job, index,
                [&](PackageItem& i) {
                    if (!found.name.empty()) {
                        i.name = found.name;
                    }
                    const std::string& v = item.action == Action::Uninstall ? found.installed_version
                                                                             : found.latest_version;
                    if (!i.version && !v.empty()) {
                        i.version = v;
                    }
                },
                true);
        }
    };
    const RunResult r = WingetRunner::stream(as, api_command_line(exe, args), on_output, cancel, false,
                                             0xFFFFFFFFUL, {"cancel\n", kApiStopGraceMs});
    {
        const std::lock_guard lock(reader_mu);
        reader.finish();
        append_file(log, reader.take_log());
    }
    {
        const std::lock_guard lock(mu_);
        if (stopping_) {
            LSW_AGENT_INFO("pkg: job {} item {} stopped with the agent", job, index);
            return true;
        }
    }
    if (!r.cancelled && WingetApi::item_falls_back(r.ran, r.exit_code, reader)) {
        const auto& e = reader.error();
        const std::string why = !r.ran ? r.error
                                       : "exit code " + std::to_string(r.exit_code) +
                                             (e ? ", " + e->stage + ": " + e->message : std::string{});
        append_file(log, "> winget's COM API did not take it (" + why + "); winget.exe runs it\n");
        LSW_AGENT_INFO("pkg: job {} item {}: winget's COM API did not take it ({}); winget.exe runs it",
                       job, index, why);
        return false;
    }
    ExitVerdict verdict = WingetApi::verdict(r.exit_code, reader, item.action, as.account());
    if (r.cancelled) {
        verdict.state = ItemState::Cancelled;
        verdict.message = "cancelled";
        verdict.reason = reason::kCancelled;
    }
    std::optional<int> code;
    if (verdict.state == ItemState::Cancelled) {
        code = r.exit_code;
    } else if (reader.result()) {
        code = WingetApi::exit_code_of(*reader.result(), item.action);
    } else if (reader.error() && reader.error()->hresult) {
        code = *reader.error()->hresult;
    }
    append_file(log, "> " + std::string{state_name(verdict.state)} +
                         (verdict.hresult ? " (" + *verdict.hresult + ")" : std::string{}) +
                         (verdict.message && *verdict.message != state_name(verdict.state)
                              ? ", " + *verdict.message
                              : std::string{}) +
                         "\n");
    LSW_AGENT_INFO("pkg: job {} item {} ended {} through winget's COM API, exit={}", job, index,
                   state_name(verdict.state), r.exit_code);
    change(job, index, [&](PackageItem& i) {
        i.state = verdict.state;
        i.message = verdict.message;
        i.reason = verdict.reason;
        i.exit_code = code;
        i.hresult = verdict.hresult;
        if (!reader.packages().empty() && !reader.packages().front().name.empty()) {
            i.name = reader.packages().front().name;
        }
    });
    return true;
}

nlohmann::json PackageService::status(const nlohmann::json& params) {
    nlohmann::json out = {{"available", false},
                          {"winget_version", nullptr},
                          {"sources", nlohmann::json::array()},
                          {"reason", nullptr}};
    std::optional<win::RunAs> as;
    try {
        as = user(false);
    } catch (const std::exception& e) {
        LSW_AGENT_DEBUG("pkg: status without a user: {}", e.what());
        out["reason"] = "no user is logged on to Windows";
        return out;
    }
    const auto exe = WingetRunner::locate(*as);
    if (!exe) {
        out["reason"] = "winget is not installed (App Installer is missing)";
        return out;
    }
    const std::string winget = util::TextEncoding::to_utf8(*exe);
    const auto ran = WingetRunner::capture(
        *as, wide(WingetCommand::command_line(winget, WingetCommand::version())), 60000);
    const auto version = WingetOutput::version(ran.output);
    if (!ran.ran || !version) {
        out["reason"] = "winget does not run: " +
                        (ran.ran ? first_line(ran.output) : ran.error);
        return out;
    }
    out["winget_version"] = *version;
    if (!WingetOutput::at_least(*version, kLeastMajor, kLeastMinor)) {
        out["reason"] = "App Installer is too old (winget " + *version + "); Packages needs winget " +
                        std::to_string(kLeastMajor) + "." + std::to_string(kLeastMinor) +
                        " or newer";
        return out;
    }
    if (bool_param(params, "refresh")) {
        const auto updated = WingetRunner::capture(
            *as, wide(WingetCommand::command_line(winget, WingetCommand::source_update())));
        if (!updated.ran || updated.exit_code != 0) {
            fail("pkg_status: winget source update", updated);
        }
        LSW_AGENT_INFO("pkg: sources refreshed");
    }
    const auto listed = WingetRunner::capture(
        *as, wide(WingetCommand::command_line(winget, WingetCommand::sources())));
    std::vector<std::future<nlohmann::json>> details;
    for (const auto& name : WingetOutput::source_names(listed.output)) {
        details.push_back(std::async(std::launch::async, [&, name] {
            const auto r = WingetRunner::capture(
                *as, wide(WingetCommand::command_line(winget, WingetCommand::source(name))));
            std::optional<std::string> refreshed;
            if (const auto stamp = WingetOutput::source_updated(r.output)) {
                refreshed = utc_from_local(*stamp);
            }
            return nlohmann::json{{"name", name}, {"refreshed_at", optional_json(refreshed)}};
        }));
    }
    for (auto& d : details) {
        out["sources"].push_back(d.get());
    }
    out["available"] = true;
    return out;
}

nlohmann::json PackageService::search(const nlohmann::json& params) {
    const std::string query = required(params, "query", "pkg_search");
    const auto source = source_param(params);
    int count = kDefaultCount;
    if (const auto it = params.find("count"); it != params.end() && it->is_number_integer()) {
        count = std::clamp(it->get<int>(), 1, kMostCount);
    }
    const win::RunAs as = user(false);
    nlohmann::json results = nlohmann::json::array();
    if (const auto api = api_read(as, WingetApi::search_args(query, source, bool_param(params, "exact"), count))) {
        for (const auto& p : *api) {
            std::string match = p.match;
            if (match == "package_family_name" || match == "product_code") {
                match = "id";
            } else if (match.empty()) {
                match = WingetOutput::match_kind({}, p.id, query);
            }
            results.push_back({{"id", p.id},
                               {"name", p.name},
                               {"version", p.latest_version},
                               {"source", p.source},
                               {"match", match}});
        }
        return {{"results", std::move(results)}};
    }
    const std::string winget = util::TextEncoding::to_utf8(winget_for(as));
    const auto r = WingetRunner::capture(
        as, wide(WingetCommand::command_line(
                winget, WingetCommand::search(query, source, bool_param(params, "exact"), count))));
    if (r.ran && r.exit_code == WingetOutput::kNoPackagesFound) {
        return {{"results", std::move(results)}};
    }
    if (!r.ran || r.exit_code != 0) {
        fail("pkg_search", r);
    }
    for (const auto& hit : WingetOutput::search(r.output, query, source.value_or(""))) {
        results.push_back({{"id", hit.id},
                           {"name", hit.name},
                           {"version", hit.version},
                           {"source", hit.source},
                           {"match", hit.match}});
    }
    return {{"results", std::move(results)}};
}

nlohmann::json PackageService::show(const nlohmann::json& params) {
    const std::string id = required(params, "id", "pkg_show");
    const auto source = source_param(params);
    const bool want_versions = bool_param(params, "versions");
    const win::RunAs as = user(false);
    const std::string winget = util::TextEncoding::to_utf8(winget_for(as));
    const auto run = [&](WingetCommand::Args args) {
        return std::async(std::launch::async, [&as, &winget, args = std::move(args)] {
            return WingetRunner::capture(as, wide(WingetCommand::command_line(winget, args)));
        });
    };
    if (auto api = api_read(as, WingetApi::show_args(id, source, want_versions));
        api && !api->empty() && api->front().detailed) {
        return show_from_api(api->front(), as, winget, source, want_versions);
    }
    // The first call alone, so that only one process refreshes a source that is due.
    const RunResult shown = WingetRunner::capture(
        as, wide(WingetCommand::command_line(winget, WingetCommand::show(id, source, false))));
    const auto info = WingetOutput::show(shown.output);
    if (!shown.ran || shown.exit_code != 0 || !info) {
        fail("pkg_show", shown);
    }
    auto versions = want_versions ? std::optional{run(WingetCommand::show(id, source, true))}
                                  : std::nullopt;
    auto user_scope = run(WingetCommand::show_for(id, source, "--scope", "user"));
    auto machine_scope = run(WingetCommand::show_for(id, source, "--scope", "machine"));
    const std::vector<std::string> arches = {"x64", "x86", "arm64"};
    std::vector<std::future<RunResult>> arch_runs;
    for (const auto& a : arches) {
        arch_runs.push_back(run(WingetCommand::show_for(id, source, "--architecture", a)));
    }
    auto installed = run(WingetCommand::list(std::nullopt, false));
    auto pins = run(WingetCommand::pins());

    const auto has_installer = [](std::future<RunResult>& f) {
        const auto r = f.get();
        const auto i = WingetOutput::show(r.output);
        return r.ran && r.exit_code == 0 && i && !i->installer_type.empty();
    };
    nlohmann::json scopes = nlohmann::json::array();
    const bool user_ok = has_installer(user_scope);
    const bool machine_ok = has_installer(machine_scope);
    if (user_ok) {
        scopes.push_back("user");
    }
    if (machine_ok) {
        scopes.push_back("machine");
    }
    nlohmann::json architectures = nlohmann::json::array();
    for (std::size_t i = 0; i < arches.size(); ++i) {
        if (has_installer(arch_runs[i])) {
            architectures.push_back(arches[i]);
        }
    }
    nlohmann::json requires_elevation = nullptr;
    if (machine_ok && !user_ok) {
        requires_elevation = true;
    } else if (user_ok && !machine_ok) {
        requires_elevation = false;
    }

    const auto installed_list = WingetOutput::installed(installed.get().output);
    const auto pin_list = WingetOutput::pins(pins.get().output);
    nlohmann::json installed_json = nullptr;
    for (const auto& e : installed_list) {
        if (WingetTable::iequals(e.id, info->id)) {
            installed_json = {{"version", e.version},
                              {"scope", nullptr},
                              {"source", e.source.empty() ? nlohmann::json(nullptr)
                                                          : nlohmann::json(e.source)}};
            break;
        }
    }
    if (!installed_json.is_null()) {
        auto in_machine = run(WingetCommand::list(info->id, false, std::string{"machine"}));
        const auto r = in_machine.get();
        installed_json["scope"] = r.ran && r.exit_code == 0 &&
                                          !WingetOutput::installed(r.output).empty()
                                      ? "machine"
                                      : "user";
    }
    nlohmann::json dependencies = nlohmann::json::array();
    for (const auto& dep : info->dependencies) {
        const bool present = std::any_of(installed_list.begin(), installed_list.end(),
                                         [&](const InstalledEntry& e) {
                                             return WingetTable::iequals(e.id, dep);
                                         });
        dependencies.push_back({{"id", dep}, {"installed", present}});
    }
    nlohmann::json out = {
        {"id", info->id},
        {"name", info->name},
        {"publisher", info->publisher},
        {"version", info->version},
        {"description", info->description},
        {"license", info->license},
        {"license_url", info->license_url},
        {"homepage", info->homepage},
        {"release_notes_url", info->release_notes_url},
        {"installer_type", info->installer_type},
        {"architectures", std::move(architectures)},
        {"scopes", std::move(scopes)},
        {"requires_elevation", requires_elevation},
        {"tags", info->tags},
        {"moniker", info->moniker},
        {"dependencies", std::move(dependencies)},
        {"installed", installed_json},
        {"pinned", pin_json(pin_list, info->id)},
    };
    if (versions) {
        out["versions"] = WingetOutput::versions(versions->get().output);
    }
    return out;
}

nlohmann::json PackageService::show_from_api(const ApiPackage& p, const win::RunAs& as,
                                             const std::string& winget,
                                             const std::optional<std::string>& source,
                                             bool want_versions) {
    // The API carries no moniker and no dependencies: winget.exe's show still gives those, its
    // labels read in every language winget ships (WingetStrings).
    auto shown = std::async(std::launch::async, [&] {
        return WingetRunner::capture(
            as, wide(WingetCommand::command_line(winget, WingetCommand::show(p.id, source, false))));
    });
    auto pins = std::async(std::launch::async, [&] {
        return WingetRunner::capture(as, wide(WingetCommand::command_line(winget, WingetCommand::pins())));
    });
    auto installed = std::async(std::launch::async, [&] { return api_read(as, WingetApi::list_args(false)); });
    const auto info = WingetOutput::show(shown.get().output);
    const auto pin_list = WingetOutput::pins(pins.get().output);
    std::vector<std::string> installed_ids;
    if (const auto listed = installed.get()) {
        for (const auto& e : *listed) {
            installed_ids.push_back(e.id);
        }
    } else {
        const auto r = WingetRunner::capture(
            as, wide(WingetCommand::command_line(winget, WingetCommand::list(std::nullopt, false))));
        for (const auto& e : WingetOutput::installed(r.output)) {
            installed_ids.push_back(e.id);
        }
    }

    const bool user_ok = std::find(p.scopes.begin(), p.scopes.end(), "user") != p.scopes.end();
    const bool machine_ok = std::find(p.scopes.begin(), p.scopes.end(), "machine") != p.scopes.end();
    nlohmann::json requires_elevation = nullptr;
    if (machine_ok && !user_ok) {
        requires_elevation = true;
    } else if (user_ok && !machine_ok) {
        requires_elevation = false;
    }
    nlohmann::json installed_json = nullptr;
    if (p.installed) {
        installed_json = {{"version", p.installed_version},
                          {"scope", p.scope.empty() ? nlohmann::json(nullptr) : nlohmann::json(p.scope)},
                          {"source", p.source.empty() ? nlohmann::json(nullptr) : nlohmann::json(p.source)}};
    }
    nlohmann::json dependencies = nlohmann::json::array();
    if (info) {
        for (const auto& dep : info->dependencies) {
            const bool present = std::any_of(installed_ids.begin(), installed_ids.end(),
                                             [&](const std::string& i) { return WingetTable::iequals(i, dep); });
            dependencies.push_back({{"id", dep}, {"installed", present}});
        }
    }
    nlohmann::json out = {
        {"id", p.id},
        {"name", p.name},
        {"publisher", p.publisher},
        {"version", p.latest_version},
        {"description", p.description},
        {"license", p.license},
        {"license_url", p.license_url},
        {"homepage", p.homepage},
        {"release_notes_url", p.release_notes_url},
        {"installer_type", p.installer_type},
        {"architectures", p.architectures},
        {"scopes", p.scopes},
        {"requires_elevation", requires_elevation},
        {"tags", p.tags},
        {"moniker", info ? info->moniker : std::string{}},
        {"dependencies", std::move(dependencies)},
        {"installed", installed_json},
        {"pinned", pin_json(pin_list, p.id)},
    };
    if (want_versions) {
        out["versions"] = p.versions;
    }
    return out;
}

nlohmann::json PackageService::list(const nlohmann::json& params) {
    const bool all = bool_param(params, "all");
    const win::RunAs as = user(false);
    const std::string winget = util::TextEncoding::to_utf8(winget_for(as));
    if (const auto api = api_read(as, WingetApi::list_args(false))) {
        const auto pin_list = WingetOutput::pins(
            WingetRunner::capture(as, wide(WingetCommand::command_line(winget, WingetCommand::pins())))
                .output);
        nlohmann::json packages = nlohmann::json::array();
        for (const auto& p : *api) {
            const bool managed = !p.source.empty();
            if (!managed && !all) {
                continue;
            }
            const bool newer = p.update_available && !p.latest_version.empty();
            nlohmann::json one = {{"id", p.id},
                                  {"name", p.name},
                                  {"installed", p.installed_version},
                                  {"available", newer ? nlohmann::json(p.latest_version) : nlohmann::json(nullptr)},
                                  {"source", managed ? nlohmann::json(p.source) : nlohmann::json(nullptr)},
                                  {"pinned", pin_json(pin_list, p.id)},
                                  {"managed", managed}};
            // Only the API knows it; a job's op passes it back so the item runs in it.
            if (p.scope == "user" || p.scope == "machine") {
                one["scope"] = p.scope;
            }
            packages.push_back(std::move(one));
        }
        return {{"packages", std::move(packages)}};
    }
    const auto r = WingetRunner::capture(
        as, wide(WingetCommand::command_line(winget, WingetCommand::list(std::nullopt, false))));
    const auto pin_list = WingetOutput::pins(
        WingetRunner::capture(as, wide(WingetCommand::command_line(winget, WingetCommand::pins())))
            .output);
    nlohmann::json packages = nlohmann::json::array();
    if (r.ran && r.exit_code == WingetOutput::kNoPackagesFound) {
        return {{"packages", std::move(packages)}};
    }
    if (!r.ran || r.exit_code != 0) {
        fail("pkg_list", r);
    }
    for (const auto& e : WingetOutput::installed(r.output)) {
        const bool managed = !e.source.empty();
        if (!managed && !all) {
            continue;
        }
        packages.push_back({{"id", e.id},
                            {"name", e.name},
                            {"installed", e.version},
                            {"available", optional_json(e.available)},
                            {"source", managed ? nlohmann::json(e.source) : nlohmann::json(nullptr)},
                            {"pinned", pin_json(pin_list, e.id)},
                            {"managed", managed}});
    }
    return {{"packages", std::move(packages)}};
}

nlohmann::json PackageService::start_job(const nlohmann::json& params) {
    const auto ops = JobBook::parse_ops(params.value("ops", nlohmann::json{}));
    const auto scope = JobBook::parse_scope(params);
    const std::string origin = params.value("origin", std::string{"manager"});
    std::string id;
    {
        const std::lock_guard lock(mu_);
        if (!identity_) {
            throw std::runtime_error("packages are served by the agent service only");
        }
        id = book_.add(ops, scope, bool_param(params, "interactive"), origin);
        save_locked();
        publish_locked(id, false);
    }
    LSW_AGENT_INFO("pkg: job {} queued with {} op(s), scope={}", id, ops.size(),
                   scope.value_or("default"));
    wake_.notify_all();
    return {{"job", id}};
}

nlohmann::json PackageService::bootstrap() {
    const auto s = status(nlohmann::json::object());
    if (s.value("available", false)) {
        throw std::runtime_error("pkg_bootstrap: winget " +
                                 s.value("winget_version", std::string{}) + " is already installed");
    }
    std::string id;
    {
        const std::lock_guard lock(mu_);
        PackageOp op;
        op.action = Action::Install;
        op.id = "Microsoft.AppInstaller";
        id = book_.add({op}, std::string{"user"}, false, "manager", "bootstrap");
        (void)book_.update(id, 0, [](PackageItem& i) { i.name = "App Installer (winget)"; });
        save_locked();
        publish_locked(id, false);
    }
    wake_.notify_all();
    return {{"job", id}};
}

nlohmann::json PackageService::jobs(const nlohmann::json& params) {
    const auto job = optional_param(params, "job");
    const std::lock_guard lock(mu_);
    return {{"jobs", book_.list(job)}};
}

nlohmann::json PackageService::job_log(const nlohmann::json& params) {
    const std::string job = required(params, "job", "pkg_job_log");
    const auto item_it = params.find("item");
    if (item_it == params.end() || !item_it->is_number_integer() || item_it->get<long long>() < 0) {
        throw std::invalid_argument("pkg_job_log: missing item");
    }
    const auto item = static_cast<std::size_t>(item_it->get<long long>());
    std::uint64_t offset = 0;
    if (const auto it = params.find("offset"); it != params.end() && it->is_number_integer() &&
                                               it->get<long long>() > 0) {
        offset = static_cast<std::uint64_t>(it->get<long long>());
    }
    bool item_done = false;
    {
        const std::lock_guard lock(mu_);
        const PackageJob* j = book_.find(job);
        if (j == nullptr) {
            throw std::invalid_argument("pkg_job_log: no job " + job);
        }
        if (item >= j->items.size()) {
            throw std::invalid_argument("pkg_job_log: job " + job + " has no item " +
                                        std::to_string(item));
        }
        item_done = finished(j->items[item].state);
    }
    std::ifstream in(std::filesystem::path{log_path(job, item)}, std::ios::binary);
    std::string text;
    std::uint64_t size = 0;
    if (in) {
        in.seekg(0, std::ios::end);
        size = static_cast<std::uint64_t>(in.tellg());
        if (offset < size) {
            in.seekg(static_cast<std::streamoff>(offset));
            text.resize(static_cast<std::size_t>(std::min<std::uint64_t>(size - offset, kMostLogChunk)));
            in.read(text.data(), static_cast<std::streamsize>(text.size()));
            text.resize(static_cast<std::size_t>(in.gcount()));
            std::size_t cut = text.size();
            while (cut > 0 && (static_cast<unsigned char>(text[cut - 1]) & 0xC0) == 0x80) {
                --cut;
            }
            if (cut > 0 && (static_cast<unsigned char>(text[cut - 1]) & 0xC0) == 0xC0) {
                --cut;
                text.resize(cut);
            }
        }
    }
    const std::uint64_t next = std::min(size, offset + text.size());
    return {{"text", text}, {"next_offset", std::max(next, offset)}, {"done", item_done && next >= size}};
}

nlohmann::json PackageService::cancel(const nlohmann::json& params) {
    const std::string job = required(params, "job", "pkg_cancel");
    std::optional<std::size_t> item;
    if (const auto it = params.find("item"); it != params.end() && !it->is_null()) {
        if (!it->is_number_integer() || it->get<long long>() < 0) {
            throw std::invalid_argument("pkg_cancel: item must be an item index");
        }
        item = static_cast<std::size_t>(it->get<long long>());
    }
    const std::lock_guard lock(mu_);
    const auto running = book_.cancel(job, item);
    if (running_ && running_->job == job &&
        std::find(running.begin(), running.end(), running_->item) != running.end()) {
        running_->cancel->raise();
    }
    LSW_AGENT_INFO("pkg: cancel job {} item {}", job, item ? std::to_string(*item) : "all");
    save_locked();
    publish_locked(job, false);
    finish_job_locked(job);
    return nlohmann::json::object();
}

nlohmann::json PackageService::pin(const nlohmann::json& params) {
    const std::string id = required(params, "id", "pkg_pin");
    const auto version = optional_param(params, "version");
    const bool remove = bool_param(params, "remove");
    const win::RunAs as = user(false);
    const std::string winget = util::TextEncoding::to_utf8(winget_for(as));
    const auto args = remove ? WingetCommand::pin_remove(id) : WingetCommand::pin_add(id, version);
    const auto r = WingetRunner::capture(as, wide(WingetCommand::command_line(winget, args)));
    if (r.ran && (r.exit_code == 0 || (remove && r.exit_code == kPinMissing))) {
        LSW_AGENT_INFO("pkg: {} pin {}{}", remove ? "removed the" : "added a", id,
                       version ? " " + *version : std::string{});
        return nlohmann::json::object();
    }
    fail("pkg_pin", r);
}

}
