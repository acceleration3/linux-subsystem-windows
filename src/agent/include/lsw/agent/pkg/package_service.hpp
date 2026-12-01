#pragma once

#include "lsw/agent/pkg/job_book.hpp"
#include "lsw/agent/pkg/winget_api.hpp"
#include "lsw/agent/rpc/event_source.hpp"

#include <nlohmann/json.hpp>

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace lsw::agent::win {
class RunAs;
}

namespace lsw::agent::pkg {

class CancelSignal;
class PackageEvents;

// Windows packages through winget, for the Packages page and lsw-manager pkg. The service owns
// the jobs: they run one item at a time on its own thread as the logged-on user, survive the
// connection that started them, are kept in C:\ProgramData\LSW\packages\jobs.json with one log
// per item beside it, and are published as pkg.job events to every connection.
class PackageService {
public:
    using Identity = std::function<win::RunAs(bool elevated)>;

    PackageService();
    ~PackageService();

    PackageService(const PackageService&) = delete;
    PackageService& operator=(const PackageService&) = delete;

    void start(Identity identity);
    void stop();

    [[nodiscard]] nlohmann::json status(const nlohmann::json& params);
    [[nodiscard]] nlohmann::json search(const nlohmann::json& params);
    [[nodiscard]] nlohmann::json show(const nlohmann::json& params);
    [[nodiscard]] nlohmann::json list(const nlohmann::json& params);
    [[nodiscard]] nlohmann::json start_job(const nlohmann::json& params);
    [[nodiscard]] nlohmann::json jobs(const nlohmann::json& params);
    [[nodiscard]] nlohmann::json job_log(const nlohmann::json& params);
    [[nodiscard]] nlohmann::json cancel(const nlohmann::json& params);
    [[nodiscard]] nlohmann::json pin(const nlohmann::json& params);
    [[nodiscard]] nlohmann::json bootstrap();

    // One per connection: every pkg.job event reaches every connection.
    [[nodiscard]] std::unique_ptr<rpc::EventSource> subscribe();

private:
    struct Running {
        std::string job;
        std::size_t item = 0;
        std::shared_ptr<CancelSignal> cancel;
    };

    [[nodiscard]] win::RunAs user(bool elevated) const;
    [[nodiscard]] std::wstring winget_for(const win::RunAs& as) const;

    // lsw-agent.exe, when winget's COM API metadata is next to it, for --winget.
    [[nodiscard]] static std::optional<std::wstring> api_exe();
    // A read through lsw-agent --winget; nullopt when it gave no answer and winget.exe should.
    [[nodiscard]] static std::optional<std::vector<ApiPackage>>
    api_read(const win::RunAs& as, const std::vector<std::string>& args);

    void run();
    void run_item(const std::string& job, std::size_t item);
    // Runs the item through winget's COM API; false when the API did not take it.
    [[nodiscard]] bool run_item_api(const std::string& job, std::size_t index, const PackageItem& item,
                                    const std::optional<std::string>& scope, bool interactive,
                                    const win::RunAs& as, const CancelSignal& cancel,
                                    const std::wstring& exe);
    [[nodiscard]] static bool pinned(const std::string& id, const win::RunAs& as);
    // The scope id is installed in for the user as (unelevated): winget's COM API's record of
    // it, else whether a user-scope listing (the API's, else winget.exe's) has it.
    [[nodiscard]] static std::optional<std::string> installed_scope(const std::string& id,
                                                                    const win::RunAs& as);
    [[nodiscard]] static nlohmann::json show_from_api(const ApiPackage& package, const win::RunAs& as,
                                                      const std::string& winget,
                                                      const std::optional<std::string>& source,
                                                      bool want_versions);
    void expand_upgrades(const std::string& job, std::size_t item, const win::RunAs& as);
    [[nodiscard]] std::optional<std::string> refusal(const PackageItem& item, const win::RunAs& as);

    void change(const std::string& job, std::size_t item,
                const std::function<void(PackageItem&)>& edit, bool progress_only = false);
    void publish_locked(const std::string& job, bool progress_only);
    void save_locked();
    void load();
    void finish_job_locked(const std::string& job);

    [[nodiscard]] static std::wstring root();
    [[nodiscard]] static std::wstring log_path(const std::string& job, std::size_t item);

    Identity identity_;
    std::shared_ptr<PackageEvents> events_;

    std::mutex mu_;
    std::condition_variable wake_;
    JobBook book_;
    std::optional<Running> running_;
    std::map<std::string, std::chrono::steady_clock::time_point> last_progress_;
    bool stopping_ = false;
    bool started_ = false;
    std::thread worker_;
};

}
