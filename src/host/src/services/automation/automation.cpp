#include "lsw/host/services/automation/automation.hpp"

#include "lsw/base/log.hpp"
#include "lsw/host/link/agent_reply.hpp"
#include "lsw/host/link/agent_rpc_client.hpp"
#include "lsw/host/services/automation/window_query.hpp"
#include "lsw/linkproto/commands.hpp"
#include "lsw/linkproto/features.hpp"

#include <nlohmann/json.hpp>
#include <thread>
#include <utility>

namespace lsw::host::services::automation {

namespace {

using Failure = Outcome::Failure;
using nlohmann::json;
using namespace std::chrono_literals;

const QString& update_hint() {
    static const QString hint = QStringLiteral(
        "Update the guest agent: the manager's Maintenance page, or the guest_update MCP tool.");
    return hint;
}

}  // namespace

Automation::Automation(link::AgentRpcClient& agent, QmpChannel& qmp, QString files)
    : agent_(agent), qmp_(qmp), files_(std::move(files)) {}

Outcome Automation::call(const char* cmd, const json& params, std::chrono::milliseconds timeout) {
    const link::AgentReply reply = agent_.request(cmd, params, timeout);
    if (reply.ok) {
        return Outcome::done(reply.body.is_object() ? reply.body : json{{"result", reply.body}});
    }
    const QString error = QString::fromStdString(reply.error);
    if (error.startsWith(QLatin1String("unknown command"))) {
        return Outcome::fail(Failure::TooOld,
                             QStringLiteral("LSW in Windows is too old: its agent has no %1. %2")
                                 .arg(QLatin1String(cmd), update_hint()));
    }
    if (error.startsWith(QLatin1String("the agent did not answer"))) {
        return Outcome::fail(Failure::Timeout, error);
    }
    if (error.startsWith(QLatin1String("agent unreachable")) ||
        error.startsWith(QLatin1String("the connection to the agent dropped")) ||
        error.contains(QLatin1String("shutting down"))) {
        forget_features();
        return unreachable();
    }
    return Outcome::fail(Failure::Refused, error);
}

Outcome Automation::unreachable() {
    const auto status = qmp_.execute({{QStringLiteral("execute"), QStringLiteral("query-status")}});
    if (status.state == QmpChannel::Answer::State::Off) {
        return Outcome::fail(Failure::Offline, status.error);
    }
    return Outcome::fail(
        Failure::Unreachable,
        QStringLiteral("the VM runs but the agent in Windows does not answer: Windows may still "
                       "be starting or show a boot screen. key_press, mouse with coordinates "
                       "boot or tablet, type_text via keys and screenshot source boot work "
                       "without it."));
}

void Automation::forget_features() {
    const std::lock_guard lock{features_mutex_};
    features_.reset();
}

Outcome Automation::features(QStringList* out, std::chrono::milliseconds max_age) {
    {
        const std::lock_guard lock{features_mutex_};
        if (features_ && std::chrono::steady_clock::now() - features_at_ <= max_age) {
            *out = *features_;
            return Outcome::done();
        }
    }
    const Outcome info = call(linkproto::cmd::kSystemInfo, json::object(), 5s);
    if (!info.ok()) {
        return info;
    }
    QStringList listed;
    if (const auto it = info.detail.find("features"); it != info.detail.end() && it->is_array()) {
        for (const auto& entry : *it) {
            if (entry.is_string()) {
                listed << QString::fromStdString(entry.get<std::string>());
            }
        }
    }
    const std::lock_guard lock{features_mutex_};
    features_ = listed;
    features_at_ = std::chrono::steady_clock::now();
    *out = std::move(listed);
    return Outcome::done();
}

Outcome Automation::need(const char* feature, const QString& what) {
    QStringList listed;
    // A long cache, asked again once before saying no: the agent may have just been updated.
    for (const auto age : {std::chrono::milliseconds(30s), std::chrono::milliseconds(1s)}) {
        if (Outcome got = features(&listed, age); !got.ok()) {
            return got;
        }
        if (listed.contains(QLatin1String(feature))) {
            return Outcome::done();
        }
    }
    LSW_INFO("automation: the agent lacks {} for {}", feature, what.toStdString());
    return Outcome::fail(Failure::TooOld,
                         QStringLiteral("LSW in Windows is too old for %1: its agent does not "
                                        "have %2. %3")
                             .arg(what, QLatin1String(feature), update_hint()));
}

bool Automation::has(const char* feature) {
    QStringList listed;
    return features(&listed, 30s).ok() && listed.contains(QLatin1String(feature));
}

Outcome Automation::layout(DisplayLayout* out) {
    if (Outcome needed = need(linkproto::feature::kDisplayLayout,
                              QStringLiteral("desktop coordinates and display_layout"));
        !needed.ok()) {
        return needed;
    }
    Outcome got = call(linkproto::cmd::kDisplayLayout, json::object());
    if (!got.ok()) {
        return got;
    }
    const auto layout = DisplayLayout::from_json(got.detail);
    if (!layout) {
        return Outcome::fail(Failure::Refused,
                             QStringLiteral("the agent's display layout has no virtual desktop"));
    }
    *out = *layout;
    return got;
}

Outcome Automation::windows(QVector<GuestWindow>* out) {
    Outcome got = call(linkproto::cmd::kListWindows, json::object());
    if (!got.ok()) {
        return got;
    }
    out->clear();
    if (const auto it = got.detail.find("windows"); it != got.detail.end() && it->is_array()) {
        for (const auto& row : *it) {
            if (auto window = GuestWindow::from_json(row)) {
                out->push_back(std::move(*window));
            }
        }
    }
    return Outcome::done();
}

Outcome Automation::resolve(const json& window, GuestWindow* out) {
    QString why;
    const auto query = WindowQuery::from_json(
        window.is_number() ? json{{"hwnd", window.get<std::uint64_t>()}} : window, &why);
    if (!query) {
        return Outcome::fail(Failure::Invalid, why);
    }
    QVector<GuestWindow> all;
    if (Outcome listed = windows(&all); !listed.ok()) {
        return listed;
    }
    for (const auto& candidate : all) {
        if (query->matches(candidate)) {
            *out = candidate;
            return Outcome::done({{"window", candidate.to_json()}});
        }
    }
    return Outcome::fail(Failure::NotFound,
                         window.is_number()
                             ? QStringLiteral("there is no window 0x%1 any more, or it is not a "
                                              "visible top-level window")
                                   .arg(QString::number(window.get<std::uint64_t>(), 16))
                             : QStringLiteral("no window matches: %1").arg(query->describe()));
}

std::unique_lock<std::mutex> Automation::hold_input() {
    return std::unique_lock{input_mutex_};
}

Outcome Automation::from_qmp(const QmpChannel::Answer& answer) {
    switch (answer.state) {
    case QmpChannel::Answer::State::Done:
        return Outcome::done();
    case QmpChannel::Answer::State::Off:
        return Outcome::fail(Failure::Offline, answer.error);
    case QmpChannel::Answer::State::Refused:
        break;
    }
    if (answer.error.contains(QLatin1String("VM not running"))) {
        return Outcome::fail(Failure::Refused, QStringLiteral("the VM is paused"));
    }
    return Outcome::fail(Failure::Refused, answer.error);
}

void Automation::pause(std::chrono::milliseconds duration) {
    if (duration.count() > 0) {
        std::this_thread::sleep_for(duration);
    }
}

}  // namespace lsw::host::services::automation
