#pragma once

#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVector>
#include <cstdint>
#include <nlohmann/json.hpp>
#include <optional>

namespace lsw::host::services::pkg {

enum class Scope : std::uint8_t { Default, User, Machine };
enum class Action : std::uint8_t { Install, Upgrade, Uninstall };
enum class ItemState : std::uint8_t {
    Queued,
    Downloading,
    Installing,
    Done,
    Failed,
    Cancelled,
    RestartNeeded
};

[[nodiscard]] QString scope_word(Scope scope);
[[nodiscard]] std::optional<Scope> scope_from(const QString& word);
[[nodiscard]] QString action_word(Action action);
[[nodiscard]] std::optional<Action> action_from(const QString& word);
[[nodiscard]] QString state_word(ItemState state);
[[nodiscard]] ItemState state_from(const QString& word);

struct Source {
    QString name;
    QDateTime refreshed_at;
};

struct Status {
    static constexpr const char* kTooOld = "LSW in Windows is too old for Packages: update it";

    bool known = false;
    bool available = false;
    bool too_old = false;
    QString winget_version;
    QVector<Source> sources;
    QString reason;

    [[nodiscard]] static Status from_json(const nlohmann::json& body);
    [[nodiscard]] static Status too_old_agent();
    [[nodiscard]] nlohmann::json to_json() const;
};

struct SearchHit {
    QString id;
    QString name;
    QString version;
    QString source;
    QString match;

    [[nodiscard]] static SearchHit from_json(const nlohmann::json& body);
    [[nodiscard]] nlohmann::json to_json() const;
};

struct Pin {
    bool pinned = false;
    QString version;

    [[nodiscard]] static Pin from_json(const nlohmann::json& body);
    [[nodiscard]] nlohmann::json to_json() const;
};

struct Dependency {
    QString id;
    bool installed = false;
};

struct InstalledRef {
    QString version;
    QString scope;
    QString source;
};

struct Details {
    QString id;
    QString name;
    QString publisher;
    QString version;
    QString description;
    QString license;
    QString license_url;
    QString homepage;
    QString release_notes_url;
    QString installer_type;
    QStringList architectures;
    QStringList scopes;
    std::optional<bool> requires_elevation;
    QStringList tags;
    QString moniker;
    QVector<Dependency> dependencies;
    QStringList versions;
    std::optional<InstalledRef> installed;
    Pin pin;
    // From the manifest in the host's copy of winget's index; an agent sends none of them.
    QString short_description;
    QString publisher_url;
    QString release_date;
    // Where the details came from: "windows" (the agent's winget show) or "index" (the host).
    QString origin;

    // One package of a family of builds: Mozilla.Firefox.de, build "de".
    struct Build {
        QString id;
        QString build;
    };

    // From the host's index: the build this package is ("de", "MSIX", "en-US"), and every
    // package of its family, the head first. Empty for a package without builds.
    QString build;
    QVector<Build> builds;

    [[nodiscard]] static Details from_json(const nlohmann::json& body);
    [[nodiscard]] nlohmann::json to_json() const;
};

struct Installed {
    QString id;
    QString name;
    QString installed;
    QString available;
    QString source;
    Pin pin;
    bool managed = true;
    // "user" or "machine" when Windows says (an agent that reads winget's COM API), else empty.
    QString scope;

    [[nodiscard]] bool has_update() const { return managed && !available.isEmpty() && !pin.pinned; }

    [[nodiscard]] bool held() const { return managed && !available.isEmpty() && pin.pinned; }

    [[nodiscard]] static Installed from_json(const nlohmann::json& body);
    [[nodiscard]] nlohmann::json to_json() const;
};

struct Op {
    Action action = Action::Install;
    QString id;
    QString version;
    QString source;
    // The scope the package is installed in, for an upgrade or uninstall of a job without a
    // scope: the agent changes it there (an agent before this ignores it and looks it up).
    QString scope;

    [[nodiscard]] nlohmann::json to_json() const;
};

struct Item {
    QString id;
    QString name;
    Action action = Action::Install;
    QString version;
    ItemState state = ItemState::Queued;
    std::optional<qint64> bytes;
    std::optional<qint64> total_bytes;
    QString message;
    std::optional<int> exit_code;
    QString hresult;
    QString reason;
    QDateTime started_at;
    QDateTime finished_at;
    std::optional<qint64> bytes_per_second;

    [[nodiscard]] bool finished() const;
    [[nodiscard]] bool active() const;
    [[nodiscard]] bool refused_elevation() const;
    // Done because nothing had to change: already installed, or already up to date.
    [[nodiscard]] bool nothing_to_do() const;
    [[nodiscard]] std::optional<qint64> seconds() const;

    [[nodiscard]] static Item from_json(const nlohmann::json& body);
    [[nodiscard]] nlohmann::json to_json() const;
};

struct Job {
    QString id;
    QString origin;
    Scope scope = Scope::Default;
    QDateTime started_at;
    QDateTime finished_at;
    QVector<Item> items;

    [[nodiscard]] bool running() const { return !finished_at.isValid(); }

    [[nodiscard]] int count(ItemState state) const;

    [[nodiscard]] int failed() const { return count(ItemState::Failed); }

    [[nodiscard]] bool restart_needed() const { return count(ItemState::RestartNeeded) > 0; }

    [[nodiscard]] static Job from_json(const nlohmann::json& body);
    [[nodiscard]] static std::optional<Job> from_event(const nlohmann::json& frame);
    [[nodiscard]] nlohmann::json to_json() const;
};

struct LogChunk {
    QString text;
    qint64 next_offset = 0;
    bool done = false;

    [[nodiscard]] static LogChunk from_json(const nlohmann::json& body);
};

namespace reason {
inline constexpr const char* kRefusesElevation = "refuses_elevation";
inline constexpr const char* kRestartNeeded = "restart_needed";
inline constexpr const char* kNotFound = "not_found";
inline constexpr const char* kAgentRestarted = "agent_restarted";
inline constexpr const char* kCancelled = "cancelled";
inline constexpr const char* kSelfGuard = "self_guard";
inline constexpr const char* kUpToDate = "up_to_date";
inline constexpr const char* kAlreadyInstalled = "already_installed";
inline constexpr const char* kNoApplicableInstaller = "no_applicable_installer";
inline constexpr const char* kDownloadFailed = "download_failed";
inline constexpr const char* kHashMismatch = "hash_mismatch";
inline constexpr const char* kInUse = "in_use";
inline constexpr const char* kPinned = "pinned";
inline constexpr const char* kNoNetwork = "no_network";
inline constexpr const char* kDiskFull = "disk_full";
inline constexpr const char* kBlockedByPolicy = "blocked_by_policy";
inline constexpr const char* kInstallerFailed = "installer_failed";
inline constexpr const char* kWingetFailed = "winget_failed";
inline constexpr const char* kWingetMissing = "winget_missing";
inline constexpr const char* kNoUser = "no_user";
inline constexpr const char* kStartFailed = "start_failed";
}  // namespace reason

// What happened to an item, as the Activity page, `lsw pkg` and the MCP tools all say it.
[[nodiscard]] QString exit_note(const Item& item);
// One line for an item: "Installed 2024.9 in 52 s", "Downloading 6.4.0.361", "Already up to date".
[[nodiscard]] QString item_status(const Item& item);
// Its progress: "291 of 469 MB · 24 MB/s", empty when there is none.
[[nodiscard]] QString item_progress(const Item& item);
// What to do about its reason, empty when nothing: "Close Spotify in Windows and retry."
[[nodiscard]] QString reason_hint(const Item& item, const QString& user = {});
[[nodiscard]] QString format_duration(qint64 seconds);
[[nodiscard]] QString format_speed(qint64 bytes_per_second);

}  // namespace lsw::host::services::pkg
