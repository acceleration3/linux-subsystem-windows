#pragma once

#include "lsw/host/services/automation/display_layout.hpp"
#include "lsw/host/services/automation/guest_window.hpp"
#include "lsw/host/services/automation/outcome.hpp"
#include "lsw/host/services/automation/qmp_channel.hpp"

#include <QString>
#include <QStringList>
#include <QVector>
#include <chrono>
#include <mutex>
#include <nlohmann/json_fwd.hpp>
#include <optional>

namespace lsw::host::link {
class AgentRpcClient;
}

namespace lsw::host::services::automation {

// What guest automation is made of: the agent in Windows, QEMU's monitor, and the files it
// writes. It answers why something failed in the same words for every caller (the MCP tools,
// `lsw-manager auto` and macros), and it is safe to use from several threads at once.
class Automation {
public:
    static constexpr std::chrono::milliseconds kCallTimeout{10000};

    // files: where macros put their screenshots unless told otherwise.
    Automation(link::AgentRpcClient& agent, QmpChannel& qmp, QString files);

    [[nodiscard]] QmpChannel& qmp() noexcept { return qmp_; }

    [[nodiscard]] const QString& files() const noexcept { return files_; }

    // One agent RPC: the reply's body, or why not. The VM is off (Offline), its agent does not
    // answer (Unreachable), it did not answer in time (Timeout), it does not know the command
    // (TooOld), or it refused (Refused, with its words).
    [[nodiscard]] Outcome call(const char* cmd, const nlohmann::json& params,
                               std::chrono::milliseconds timeout = kCallTimeout);

    // None when the agent lists feature in system_info; TooOld naming it and what needs it, or
    // why the agent could not be asked, otherwise.
    [[nodiscard]] Outcome need(const char* feature, const QString& what);

    // Whether the agent answers and lists feature.
    [[nodiscard]] bool has(const char* feature);

    [[nodiscard]] Outcome layout(DisplayLayout* out);

    [[nodiscard]] Outcome windows(QVector<GuestWindow>* out);

    // An hwnd or a WindowQuery object: the window, or the topmost that matches.
    [[nodiscard]] Outcome resolve(const nlohmann::json& window, GuestWindow* out);

    // Held for the whole of one action that sends input, so two callers' keys or clicks do not
    // interleave.
    [[nodiscard]] std::unique_lock<std::mutex> hold_input();

    // QEMU's answer to input or the boot screen as an outcome: Offline when the VM is off.
    [[nodiscard]] static Outcome from_qmp(const QmpChannel::Answer& answer);

    static void pause(std::chrono::milliseconds duration);

private:
    [[nodiscard]] Outcome unreachable();
    [[nodiscard]] Outcome features(QStringList* out, std::chrono::milliseconds max_age);
    void forget_features();

    link::AgentRpcClient& agent_;
    QmpChannel& qmp_;
    QString files_;
    std::mutex features_mutex_;
    std::optional<QStringList> features_;
    std::chrono::steady_clock::time_point features_at_;
    std::mutex input_mutex_;
};

}  // namespace lsw::host::services::automation
