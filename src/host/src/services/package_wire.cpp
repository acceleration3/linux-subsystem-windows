#include "lsw/host/services/package_wire.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace lsw::host::services::pkg {

namespace {

using nlohmann::json;

QString text(const json& body, const char* key) {
    const auto it = body.find(key);
    return it != body.end() && it->is_string() ? QString::fromStdString(it->get<std::string>())
                                               : QString{};
}

bool flag(const json& body, const char* key, bool fallback = false) {
    const auto it = body.find(key);
    return it != body.end() && it->is_boolean() ? it->get<bool>() : fallback;
}

std::optional<qint64> integer(const json& body, const char* key) {
    const auto it = body.find(key);
    if (it == body.end() || !it->is_number()) {
        return std::nullopt;
    }
    return it->is_number_float() ? static_cast<qint64>(it->get<double>()) : it->get<qint64>();
}

QStringList strings(const json& body, const char* key) {
    QStringList out;
    const auto it = body.find(key);
    if (it == body.end() || !it->is_array()) {
        return out;
    }
    for (const auto& entry : *it) {
        if (entry.is_string()) {
            out << QString::fromStdString(entry.get<std::string>());
        }
    }
    return out;
}

QDateTime when(const json& body, const char* key) {
    const QString value = text(body, key);
    return value.isEmpty() ? QDateTime{} : QDateTime::fromString(value, Qt::ISODateWithMs);
}

json string_or_null(const QString& value) {
    return value.isEmpty() ? json(nullptr) : json(value.toStdString());
}

json string_list(const QStringList& values) {
    json out = json::array();
    for (const auto& value : values) {
        out.push_back(value.toStdString());
    }
    return out;
}

json time_or_null(const QDateTime& value) {
    return value.isValid() ? json(value.toUTC().toString(Qt::ISODate).toStdString())
                           : json(nullptr);
}

template<typename T>
json optional_number(const std::optional<T>& value) {
    return value ? json(*value) : json(nullptr);
}

struct StateName {
    ItemState state;
    const char* word;
};

constexpr std::array<StateName, 7> kStates{{
    {ItemState::Queued, "queued"},
    {ItemState::Downloading, "downloading"},
    {ItemState::Installing, "installing"},
    {ItemState::Done, "done"},
    {ItemState::Failed, "failed"},
    {ItemState::Cancelled, "cancelled"},
    {ItemState::RestartNeeded, "restart_needed"},
}};

}  // namespace

QString scope_word(Scope scope) {
    switch (scope) {
    case Scope::User:
        return QStringLiteral("user");
    case Scope::Machine:
        return QStringLiteral("machine");
    case Scope::Default:
        break;
    }
    return {};
}

std::optional<Scope> scope_from(const QString& word) {
    if (word == QLatin1String("user")) {
        return Scope::User;
    }
    if (word == QLatin1String("machine")) {
        return Scope::Machine;
    }
    return std::nullopt;
}

QString action_word(Action action) {
    switch (action) {
    case Action::Upgrade:
        return QStringLiteral("upgrade");
    case Action::Uninstall:
        return QStringLiteral("uninstall");
    case Action::Install:
        break;
    }
    return QStringLiteral("install");
}

std::optional<Action> action_from(const QString& word) {
    for (const Action action : {Action::Install, Action::Upgrade, Action::Uninstall}) {
        if (word == action_word(action)) {
            return action;
        }
    }
    return std::nullopt;
}

QString state_word(ItemState state) {
    for (const auto& entry : kStates) {
        if (entry.state == state) {
            return QString::fromLatin1(entry.word);
        }
    }
    return QStringLiteral("queued");
}

ItemState state_from(const QString& word) {
    for (const auto& entry : kStates) {
        if (word == QLatin1String(entry.word)) {
            return entry.state;
        }
    }
    return ItemState::Queued;
}

Status Status::from_json(const json& body) {
    Status out;
    out.known = true;
    out.available = flag(body, "available");
    out.winget_version = text(body, "winget_version");
    out.reason = text(body, "reason");
    if (const auto it = body.find("sources"); it != body.end() && it->is_array()) {
        for (const auto& entry : *it) {
            if (entry.is_object()) {
                out.sources.push_back({text(entry, "name"), when(entry, "refreshed_at")});
            }
        }
    }
    return out;
}

Status Status::too_old_agent() {
    Status out;
    out.known = true;
    out.too_old = true;
    out.reason = QString::fromLatin1(kTooOld);
    return out;
}

json Status::to_json() const {
    json sources_json = json::array();
    for (const auto& source : sources) {
        sources_json.push_back({{"name", source.name.toStdString()},
                                {"refreshed_at", time_or_null(source.refreshed_at)}});
    }
    return {{"available", available},
            {"winget_version", string_or_null(winget_version)},
            {"sources", sources_json},
            {"reason", string_or_null(reason)},
            {"agent_too_old", too_old}};
}

SearchHit SearchHit::from_json(const json& body) {
    return {text(body, "id"), text(body, "name"), text(body, "version"), text(body, "source"),
            text(body, "match")};
}

json SearchHit::to_json() const {
    return {{"id", id.toStdString()},
            {"name", name.toStdString()},
            {"version", version.toStdString()},
            {"source", source.toStdString()},
            {"match", match.toStdString()}};
}

Pin Pin::from_json(const json& body) {
    if (!body.is_object()) {
        return {};
    }
    return {true, text(body, "version")};
}

json Pin::to_json() const {
    if (!pinned) {
        return nullptr;
    }
    return {{"version", string_or_null(version)}};
}

Details Details::from_json(const json& body) {
    Details out;
    out.id = text(body, "id");
    out.name = text(body, "name");
    out.publisher = text(body, "publisher");
    out.version = text(body, "version");
    out.description = text(body, "description");
    out.license = text(body, "license");
    out.license_url = text(body, "license_url");
    out.homepage = text(body, "homepage");
    out.release_notes_url = text(body, "release_notes_url");
    out.installer_type = text(body, "installer_type");
    out.architectures = strings(body, "architectures");
    out.scopes = strings(body, "scopes");
    if (const auto it = body.find("requires_elevation"); it != body.end() && it->is_boolean()) {
        out.requires_elevation = it->get<bool>();
    }
    out.tags = strings(body, "tags");
    out.moniker = text(body, "moniker");
    if (const auto it = body.find("dependencies"); it != body.end() && it->is_array()) {
        for (const auto& entry : *it) {
            if (entry.is_object()) {
                out.dependencies.push_back({text(entry, "id"), flag(entry, "installed")});
            }
        }
    }
    out.versions = strings(body, "versions");
    if (const auto it = body.find("installed"); it != body.end() && it->is_object()) {
        out.installed = InstalledRef{text(*it, "version"), text(*it, "scope"), text(*it, "source")};
    }
    if (const auto it = body.find("pinned"); it != body.end()) {
        out.pin = Pin::from_json(*it);
    }
    out.short_description = text(body, "short_description");
    out.publisher_url = text(body, "publisher_url");
    out.release_date = text(body, "release_date");
    out.origin = text(body, "origin");
    if (out.origin.isEmpty()) {
        out.origin = QStringLiteral("windows");
    }
    out.build = text(body, "build");
    if (const auto it = body.find("builds"); it != body.end() && it->is_array()) {
        for (const auto& entry : *it) {
            if (entry.is_object()) {
                out.builds.push_back({text(entry, "id"), text(entry, "build")});
            }
        }
    }
    return out;
}

json Details::to_json() const {
    json dependencies_json = json::array();
    for (const auto& dependency : dependencies) {
        dependencies_json.push_back(
            {{"id", dependency.id.toStdString()}, {"installed", dependency.installed}});
    }
    json out = {{"id", id.toStdString()},
                {"name", name.toStdString()},
                {"publisher", publisher.toStdString()},
                {"version", version.toStdString()},
                {"description", description.toStdString()},
                {"license", license.toStdString()},
                {"license_url", license_url.toStdString()},
                {"homepage", homepage.toStdString()},
                {"release_notes_url", release_notes_url.toStdString()},
                {"installer_type", installer_type.toStdString()},
                {"architectures", string_list(architectures)},
                {"scopes", string_list(scopes)},
                {"requires_elevation", optional_number(requires_elevation)},
                {"tags", string_list(tags)},
                {"moniker", moniker.toStdString()},
                {"dependencies", dependencies_json},
                {"pinned", pin.to_json()}};
    if (!versions.isEmpty()) {
        out["versions"] = string_list(versions);
    }
    out["installed"] = installed ? json{{"version", installed->version.toStdString()},
                                        {"scope", installed->scope.toStdString()},
                                        {"source", installed->source.toStdString()}}
                                 : json(nullptr);
    out["short_description"] = short_description.toStdString();
    out["publisher_url"] = publisher_url.toStdString();
    out["release_date"] = release_date.isEmpty() ? json(nullptr) : json(release_date.toStdString());
    out["origin"] = origin.isEmpty() ? std::string("windows") : origin.toStdString();
    if (!builds.isEmpty()) {
        json builds_json = json::array();
        for (const auto& entry : builds) {
            builds_json.push_back(
                {{"id", entry.id.toStdString()}, {"build", entry.build.toStdString()}});
        }
        out["build"] = build.toStdString();
        out["builds"] = std::move(builds_json);
    }
    return out;
}

Installed Installed::from_json(const json& body) {
    Installed out;
    out.id = text(body, "id");
    out.name = text(body, "name");
    out.installed = text(body, "installed");
    out.available = text(body, "available");
    out.source = text(body, "source");
    if (const auto it = body.find("pinned"); it != body.end()) {
        out.pin = Pin::from_json(*it);
    }
    out.managed = flag(body, "managed", true);
    out.scope = text(body, "scope");
    if (out.scope != QLatin1String("user") && out.scope != QLatin1String("machine")) {
        out.scope.clear();
    }
    return out;
}

json Installed::to_json() const {
    json out = {{"id", id.toStdString()},
                {"name", name.toStdString()},
                {"installed", installed.toStdString()},
                {"available", string_or_null(available)},
                {"source", string_or_null(source)},
                {"pinned", pin.to_json()},
                {"managed", managed}};
    if (!scope.isEmpty()) {
        out["scope"] = scope.toStdString();
    }
    return out;
}

json Op::to_json() const {
    json out = {{"action", action_word(action).toStdString()}, {"id", id.toStdString()}};
    if (!version.isEmpty()) {
        out["version"] = version.toStdString();
    }
    if (!source.isEmpty()) {
        out["source"] = source.toStdString();
    }
    if (!scope.isEmpty() && action != Action::Install) {
        out["scope"] = scope.toStdString();
    }
    return out;
}

bool Item::finished() const {
    return state == ItemState::Done || state == ItemState::Failed ||
           state == ItemState::Cancelled || state == ItemState::RestartNeeded;
}

bool Item::active() const {
    return state == ItemState::Downloading || state == ItemState::Installing;
}

bool Item::refused_elevation() const {
    if (!reason.isEmpty()) {
        return reason == QLatin1String(reason::kRefusesElevation);
    }
    return state == ItemState::Failed &&
           message.contains(QLatin1String("elevat"), Qt::CaseInsensitive);
}

bool Item::nothing_to_do() const {
    return state == ItemState::Done && (reason == QLatin1String(reason::kUpToDate) ||
                                        reason == QLatin1String(reason::kAlreadyInstalled));
}

std::optional<qint64> Item::seconds() const {
    if (!started_at.isValid() || !finished_at.isValid()) {
        return std::nullopt;
    }
    return std::max<qint64>(0, started_at.secsTo(finished_at));
}

Item Item::from_json(const json& body) {
    Item out;
    out.id = text(body, "id");
    out.name = text(body, "name");
    out.action = action_from(text(body, "action")).value_or(Action::Install);
    out.version = text(body, "version");
    out.state = state_from(text(body, "state"));
    out.bytes = integer(body, "bytes");
    out.total_bytes = integer(body, "total_bytes");
    out.message = text(body, "message");
    if (const auto code = integer(body, "exit_code")) {
        out.exit_code = static_cast<int>(*code);
    }
    out.hresult = text(body, "hresult");
    out.reason = text(body, "reason");
    out.started_at = when(body, "started_at");
    out.finished_at = when(body, "finished_at");
    out.bytes_per_second = integer(body, "bytes_per_second");
    return out;
}

json Item::to_json() const {
    return {{"id", id.toStdString()},
            {"name", name.toStdString()},
            {"action", action_word(action).toStdString()},
            {"version", string_or_null(version)},
            {"state", state_word(state).toStdString()},
            {"bytes", optional_number(bytes)},
            {"total_bytes", optional_number(total_bytes)},
            {"message", string_or_null(message)},
            {"exit_code", optional_number(exit_code)},
            {"hresult", string_or_null(hresult)},
            {"reason", string_or_null(reason)},
            {"started_at", time_or_null(started_at)},
            {"finished_at", time_or_null(finished_at)},
            {"bytes_per_second", optional_number(bytes_per_second)},
            {"seconds", optional_number(seconds())},
            {"status", item_status(*this).toStdString()},
            {"hint", string_or_null(reason_hint(*this))}};
}

int Job::count(ItemState state) const {
    int n = 0;
    for (const auto& item : items) {
        n += item.state == state ? 1 : 0;
    }
    return n;
}

Job Job::from_json(const json& body) {
    Job out;
    out.id = text(body, "job");
    out.origin = text(body, "origin");
    out.scope = scope_from(text(body, "scope")).value_or(Scope::Default);
    out.started_at = when(body, "started_at");
    out.finished_at = when(body, "finished_at");
    if (const auto it = body.find("items"); it != body.end() && it->is_array()) {
        for (const auto& entry : *it) {
            if (entry.is_object()) {
                out.items.push_back(Item::from_json(entry));
            }
        }
    }
    return out;
}

std::optional<Job> Job::from_event(const json& frame) {
    if (!frame.is_object()) {
        return std::nullopt;
    }
    for (const char* key : {"payload", "job", "data"}) {
        const auto it = frame.find(key);
        if (it != frame.end() && it->is_object() && it->contains("items")) {
            return from_json(*it);
        }
    }
    if (frame.contains("items") && frame.contains("job")) {
        return from_json(frame);
    }
    return std::nullopt;
}

json Job::to_json() const {
    json items_json = json::array();
    for (const auto& item : items) {
        items_json.push_back(item.to_json());
    }
    return {{"job", id.toStdString()},
            {"origin", origin.toStdString()},
            {"scope", string_or_null(scope_word(scope))},
            {"started_at", time_or_null(started_at)},
            {"finished_at", time_or_null(finished_at)},
            {"items", items_json}};
}

LogChunk LogChunk::from_json(const json& body) {
    LogChunk out;
    out.text = pkg::text(body, "text");
    out.next_offset = integer(body, "next_offset").value_or(0);
    out.done = flag(body, "done");
    return out;
}

QString exit_note(const Item& item) {
    if (!item.message.isEmpty()) {
        return item.message;
    }
    if (item.state == ItemState::RestartNeeded) {
        return QStringLiteral("Windows must restart to finish%1.")
            .arg(item.exit_code ? QStringLiteral(" (exit code %1)").arg(*item.exit_code)
                                : QString{});
    }
    if (item.state != ItemState::Failed) {
        return {};
    }
    if (!item.hresult.isEmpty()) {
        return QStringLiteral("winget failed with %1.").arg(item.hresult);
    }
    if (item.exit_code) {
        return QStringLiteral("The installer ended with exit code %1.").arg(*item.exit_code);
    }
    return QStringLiteral("It failed without a reason.");
}

QString format_duration(qint64 seconds) {
    if (seconds < 60) {
        return QStringLiteral("%1 s").arg(seconds);
    }
    if (seconds < 3600) {
        const qint64 rest = seconds % 60;
        return rest == 0 ? QStringLiteral("%1 min").arg(seconds / 60)
                         : QStringLiteral("%1 min %2 s").arg(seconds / 60).arg(rest);
    }
    return QStringLiteral("%1 h %2 min").arg(seconds / 3600).arg((seconds % 3600) / 60);
}

QString format_speed(qint64 bytes_per_second) {
    const double mb = static_cast<double>(bytes_per_second) / 1e6;
    if (mb >= 1.0) {
        return QStringLiteral("%1 MB/s").arg(mb, 0, 'f', mb < 10 ? 1 : 0);
    }
    return QStringLiteral("%1 kB/s").arg(static_cast<double>(bytes_per_second) / 1e3, 0, 'f', 0);
}

namespace {

QString megabytes(qint64 bytes) {
    const double mb = static_cast<double>(bytes) / 1e6;
    return QString::number(mb, 'f', mb < 10 ? 1 : 0);
}

QString done_verb(Action action) {
    switch (action) {
    case Action::Upgrade:
        return QStringLiteral("Updated");
    case Action::Uninstall:
        return QStringLiteral("Uninstalled");
    case Action::Install:
        break;
    }
    return QStringLiteral("Installed");
}

QString sentence(QString text) {
    if (!text.isEmpty()) {
        text[0] = text[0].toUpper();
    }
    return text;
}

}  // namespace

QString item_status(const Item& item) {
    switch (item.state) {
    case ItemState::Queued:
        return QStringLiteral("Queued");
    case ItemState::Downloading:
        return QStringLiteral("Downloading %1").arg(item.version).trimmed();
    case ItemState::Installing:
        if (!item.message.isEmpty()) {
            return sentence(item.message);
        }
        return item.action == Action::Uninstall
                   ? QStringLiteral("Uninstalling")
                   : QStringLiteral("Installing %1").arg(item.version).trimmed();
    case ItemState::Done: {
        if (item.reason == QLatin1String(reason::kUpToDate)) {
            return QStringLiteral("Already up to date");
        }
        if (item.reason == QLatin1String(reason::kAlreadyInstalled)) {
            return QStringLiteral("Already installed");
        }
        QString out = QStringLiteral("%1 %2").arg(done_verb(item.action), item.version).trimmed();
        if (const auto took = item.seconds()) {
            out += QStringLiteral(" in ") + format_duration(*took);
        }
        return out;
    }
    case ItemState::Failed:
    case ItemState::RestartNeeded:
        return sentence(exit_note(item));
    case ItemState::Cancelled:
        return QStringLiteral("Cancelled");
    }
    return {};
}

QString item_progress(const Item& item) {
    if (item.state != ItemState::Downloading) {
        return {};
    }
    QStringList parts;
    if (item.bytes && item.total_bytes && *item.total_bytes > 0) {
        parts << QStringLiteral("%1 of %2 MB")
                     .arg(megabytes(*item.bytes), megabytes(*item.total_bytes));
    } else if (item.bytes) {
        parts << QStringLiteral("%1 MB").arg(megabytes(*item.bytes));
    }
    if (item.bytes_per_second && *item.bytes_per_second > 0) {
        parts << format_speed(*item.bytes_per_second);
    }
    return parts.join(QStringLiteral(" · "));
}

QString reason_hint(const Item& item, const QString& user) {
    const QString& r = item.reason;
    const QString name = item.name.isEmpty() ? item.id : item.name;
    const QString who = user.isEmpty() ? QStringLiteral("the user") : user;
    const auto is = [&r](const char* word) { return r == QLatin1String(word); };
    if (item.state == ItemState::Failed && item.refused_elevation()) {
        switch (item.action) {
        case Action::Uninstall:
            return QStringLiteral("It does not uninstall as administrator: retry it as %1 "
                                  "(scope: one user).")
                .arg(who);
        case Action::Upgrade:
            return QStringLiteral("It does not upgrade as administrator: retry it as %1 "
                                  "(scope: one user).")
                .arg(who);
        case Action::Install:
            break;
        }
        return QStringLiteral("It refuses to install as administrator: retry it as %1.").arg(who);
    }
    if (is(reason::kRestartNeeded)) {
        return QStringLiteral("Restart Windows to finish.");
    }
    if (is(reason::kNotFound)) {
        return QStringLiteral(
            "winget has no such package; lsw pkg search --all finds the right id.");
    }
    if (is(reason::kAgentRestarted)) {
        return QStringLiteral("LSW's agent in Windows restarted during the job; retry it.");
    }
    if (is(reason::kSelfGuard)) {
        return QStringLiteral("LSW keeps this one current itself.");
    }
    if (is(reason::kNoApplicableInstaller)) {
        return QStringLiteral("winget has no installer of it for this Windows; try the other scope "
                              "(one user or all users).");
    }
    if (is(reason::kDownloadFailed)) {
        return QStringLiteral("The download failed; check that Windows reaches the internet, then "
                              "retry.");
    }
    if (is(reason::kHashMismatch)) {
        return QStringLiteral("The download does not match its manifest; retry later, once the "
                              "publisher or winget-pkgs fixes it.");
    }
    if (is(reason::kInUse)) {
        return QStringLiteral("Close %1 in Windows and retry.").arg(name);
    }
    if (is(reason::kPinned)) {
        return QStringLiteral("It is pinned: unpin it first.");
    }
    if (is(reason::kNoNetwork)) {
        return QStringLiteral("Windows has no network; check the Network page, then retry.");
    }
    if (is(reason::kDiskFull)) {
        return QStringLiteral("Windows' disk is full; free space in Windows or grow the disk in "
                              "Settings, then retry.");
    }
    if (is(reason::kBlockedByPolicy)) {
        return QStringLiteral("A Windows policy blocks this install.");
    }
    if (is(reason::kInstallerFailed) || is(reason::kWingetFailed)) {
        return QStringLiteral("Its log says why: the log pane, or lsw pkg log.");
    }
    if (is(reason::kWingetMissing)) {
        return QStringLiteral("winget is missing in Windows: install App Installer (lsw pkg "
                              "bootstrap).");
    }
    if (is(reason::kNoUser)) {
        return QStringLiteral("Nobody is logged on to Windows; log on, then retry.");
    }
    if (is(reason::kStartFailed)) {
        return QStringLiteral("The installer did not start; retry.");
    }
    return {};
}

}  // namespace lsw::host::services::pkg
