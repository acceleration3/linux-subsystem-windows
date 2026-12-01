#pragma once

#include "lsw/agent/pkg/package_job.hpp"
#include "lsw/agent/pkg/winget_exit.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace lsw::agent::pkg {
// One "package" line of lsw-agent --winget.
struct ApiPackage {
    std::string id;
    std::string name;
    std::string source;
    std::string installed_version;
    std::string latest_version;
    std::string scope;
    std::string publisher;
    std::string installer_type;
    std::string match;
    std::string description;
    std::string license;
    std::string license_url;
    std::string homepage;
    std::string release_notes_url;
    std::vector<std::string> versions;
    std::vector<std::string> tags;
    std::vector<std::string> scopes;
    std::vector<std::string> architectures;
    bool installed = false;
    bool update_available = false;
    bool detailed = false;
};

struct ApiProgress {
    std::string op;
    std::string state;
    std::optional<std::uint64_t> bytes;
    std::optional<std::uint64_t> total;
};

struct ApiResult {
    std::string op;
    std::string status;
    int status_code = 0;
    bool ok = false;
    bool reboot_required = false;
    std::optional<std::int32_t> extended_error;
    std::optional<std::int64_t> installer_error;
    std::string version;
};

struct ApiError {
    std::string stage;
    std::optional<std::int32_t> hresult;
    std::string message;
};

// Reads what lsw-agent --winget writes, one JSON object per line, as the bytes come.
class WingetApiReader {
public:
    using ProgressSink = std::function<void(const ApiProgress&)>;

    explicit WingetApiReader(ProgressSink on_progress = {}) : on_progress_(std::move(on_progress)) {}

    void feed(std::string_view bytes);
    // The last line, when the process ended without a newline.
    void finish();

    // What the item's log should say about the lines read since the last call.
    [[nodiscard]] std::string take_log();

    [[nodiscard]] bool hello() const noexcept { return hello_; }
    [[nodiscard]] bool done() const noexcept { return done_; }
    [[nodiscard]] bool any_progress() const noexcept { return any_progress_; }
    [[nodiscard]] const std::string& api_version() const noexcept { return api_version_; }
    [[nodiscard]] const std::vector<ApiPackage>& packages() const noexcept { return packages_; }
    [[nodiscard]] const std::optional<ApiResult>& result() const noexcept { return result_; }
    [[nodiscard]] const std::optional<ApiError>& error() const noexcept { return error_; }

private:
    void line(std::string_view text);

    ProgressSink on_progress_;
    std::string pending_;
    std::string log_;
    std::string last_state_;
    bool hello_ = false;
    bool done_ = false;
    bool any_progress_ = false;
    std::string api_version_;
    std::vector<ApiPackage> packages_;
    std::optional<ApiResult> result_;
    std::optional<ApiError> error_;
};

// When the agent asks winget's COM API (lsw-agent --winget, as the user, unelevated) instead of
// running winget.exe and reading its English text, and what the answer means.
class WingetApi {
public:
    WingetApi() = delete;

    static constexpr int kDone = 0;
    static constexpr int kFailed = 1;
    static constexpr int kUsage = 2;
    static constexpr int kUnavailable = 3;
    static constexpr int kCancelled = 4;

    struct Route {
        bool api = false;
        // Why winget.exe runs instead, for the agent's log.
        std::string why;
    };

    // A job item goes through the API when it runs for one user unelevated (scope "user"): the
    // server does not serve an elevated token, and a machine-wide installer needs one. The API
    // knows nothing of pins, so a pinned package's install or upgrade stays with winget.exe,
    // which refuses it as winget always has.
    [[nodiscard]] static Route route(const PackageItem& item, const std::optional<std::string>& scope,
                                     bool metadata_present, bool pinned);

    [[nodiscard]] static std::vector<std::string> item_args(const PackageItem& item,
                                                            const std::optional<std::string>& scope,
                                                            bool interactive);
    [[nodiscard]] static std::vector<std::string> search_args(std::string_view query,
                                                              const std::optional<std::string>& source,
                                                              bool exact, int count);
    [[nodiscard]] static std::vector<std::string> show_args(std::string_view id,
                                                            const std::optional<std::string>& source,
                                                            bool versions);
    [[nodiscard]] static std::vector<std::string> list_args(bool upgrades_only);
    // One package's installed record, of any scope or of one ("user", "machine").
    [[nodiscard]] static std::vector<std::string> list_id_args(std::string_view id,
                                                               const std::optional<std::string>& scope);

    // The scope a job item runs in: the job's when it names one, else the op's, else, for an
    // upgrade or an uninstall of one package, the scope it is installed in (installed() asks,
    // only then): a package installed for one user is changed as that user, unelevated, since
    // winget refuses to touch it from an administrator's context (0x8A15007D). Nothing known
    // keeps the default, elevated.
    [[nodiscard]] static std::optional<std::string>
    run_scope(const std::optional<std::string>& job_scope, const PackageItem& item,
              const std::function<std::optional<std::string>()>& installed);

    // The scope a listing of one package says it is installed in: the record's own, else
    // listed_as when the listing was asked for that scope and has the package; nullopt when
    // it does not say.
    [[nodiscard]] static std::optional<std::string>
    installed_scope(const std::vector<ApiPackage>& listed, std::string_view id,
                    const std::optional<std::string>& listed_as = std::nullopt);

    // Whether a job item's run says nothing about the package, so winget.exe should do it: the
    // API is not there (3) or did not understand (2), or it stopped before it touched anything.
    [[nodiscard]] static bool item_falls_back(bool ran, int exit_code, const WingetApiReader& reader);
    // Whether a read call's run gives no answer, so winget.exe should give it.
    [[nodiscard]] static bool read_falls_back(bool ran, int exit_code, const WingetApiReader& reader);

    // The item's end, in the reasons winget.exe's exit codes give.
    [[nodiscard]] static ExitVerdict verdict(int exit_code, const WingetApiReader& reader, Action action,
                                             std::string_view account);
    // The winget error code an InstallResultStatus or UninstallResultStatus stands for, when the
    // server gave no extended error.
    [[nodiscard]] static std::optional<std::uint32_t> status_code(std::string_view status, Action action);
    // The code the item records as its exit code.
    [[nodiscard]] static int exit_code_of(const ApiResult& result, Action action);

    [[nodiscard]] static std::optional<ItemState> progress_state(const ApiProgress& p);

    [[nodiscard]] static std::optional<std::int32_t> parse_hex(std::string_view text);
};

}
