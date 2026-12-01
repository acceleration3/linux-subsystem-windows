#pragma once

#include "lsw/agent/pkg/job_book.hpp"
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

    void run();
    void run_item(const std::string& job, std::size_t item);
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
