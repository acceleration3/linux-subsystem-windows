#include "lsw/host/services/package_wire.hpp"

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
    return out;
}

json Installed::to_json() const {
    return {{"id", id.toStdString()},
            {"name", name.toStdString()},
            {"installed", installed.toStdString()},
            {"available", string_or_null(available)},
            {"source", string_or_null(source)},
            {"pinned", pin.to_json()},
            {"managed", managed}};
}

json Op::to_json() const {
    json out = {{"action", action_word(action).toStdString()}, {"id", id.toStdString()}};
    if (!version.isEmpty()) {
        out["version"] = version.toStdString();
    }
    if (!source.isEmpty()) {
        out["source"] = source.toStdString();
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
    return state == ItemState::Failed &&
           message.contains(QLatin1String("elevat"), Qt::CaseInsensitive);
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
            {"hresult", string_or_null(hresult)}};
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

}  // namespace lsw::host::services::pkg
