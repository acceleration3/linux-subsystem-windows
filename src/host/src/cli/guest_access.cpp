#include "lsw/host/cli/guest_access.hpp"

#include "lsw/host/config/manager_settings.hpp"
#include "lsw/host/config/settings.hpp"
#include "lsw/host/config/vm_state.hpp"
#include "lsw/host/link/agent_reply.hpp"
#include "lsw/host/link/agent_rpc_client.hpp"
#include "lsw/host/services/automation/lifecycle_qmp.hpp"
#include "lsw/host/services/guest_starter.hpp"
#include "lsw/host/vm/domain_importer.hpp"
#include "lsw/host/vm/libvirt_connection.hpp"
#include "lsw/host/vm/lifecycle.hpp"
#include "lsw/linkproto/commands.hpp"
#include "lsw/linkproto/envelope.hpp"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QThread>
#include <nlohmann/json.hpp>
#include <optional>

namespace lsw::host::cli {

struct LocalGuestAccess::Parts {
    config::Settings settings;
    config::ManagerSettings manager_settings;
    config::VmState vms;
    vm::LibvirtConnection libvirt;
    vm::Lifecycle lifecycle{libvirt};
    link::AgentRpcClient rpc;
    std::optional<services::automation::LifecycleQmp> qmp;
    bool libvirt_open = false;
    bool looked_up = false;
};

LocalGuestAccess::LocalGuestAccess() : parts_(std::make_unique<Parts>()) {
    parts_->qmp.emplace(parts_->lifecycle, [this]() -> std::optional<QUuid> {
        const config::VmRecord* found = record();
        if (found == nullptr) {
            return std::nullopt;
        }
        if (!parts_->libvirt_open) {
            parts_->libvirt_open = parts_->libvirt.open() == 0;
        }
        return found->uuid;
    });
}

const config::VmRecord* LocalGuestAccess::record() {
    // The VM is libvirt's lsw domain, as the manager finds it at start. Looked up on the first
    // command that needs Windows, so the ones that do not never open libvirt.
    if (parts_->vms.primary() == nullptr && !parts_->looked_up) {
        parts_->looked_up = true;
        parts_->libvirt_open = parts_->libvirt.open() == 0;
        if (parts_->libvirt_open) {
            (void)vm::DomainImporter::import_existing(parts_->libvirt, parts_->settings,
                                                      parts_->vms);
        }
        if (const config::VmRecord* found = parts_->vms.primary()) {
            parts_->rpc.set_target(found->vsock_cid, linkproto::kAgentTcpPort);
        }
    }
    return parts_->vms.primary();
}

LocalGuestAccess::~LocalGuestAccess() = default;

link::AgentRpcClient& LocalGuestAccess::rpc() {
    return parts_->rpc;
}

services::automation::QmpChannel& LocalGuestAccess::qmp() {
    return *parts_->qmp;
}

QString LocalGuestAccess::config_dir() const {
    return parts_->settings.config_dir();
}

QString LocalGuestAccess::cache_dir() const {
    return parts_->settings.cache_dir();
}

bool LocalGuestAccess::answers_now() {
    using namespace std::chrono_literals;
    return record() != nullptr && answers(2s);
}

QString LocalGuestAccess::guest_user() const {
    return parts_->manager_settings.string_value(config::ManagerSettings::Key::kGuestUser);
}

bool LocalGuestAccess::answers(std::chrono::milliseconds timeout) {
    return parts_->rpc.request(linkproto::cmd::kSystemInfo, nlohmann::json::object(), timeout).ok;
}

ExitCode LocalGuestAccess::ensure(bool may_start, Output& out, QString* why) {
    using namespace std::chrono_literals;
    const config::VmRecord* record = this->record();
    if (record == nullptr) {
        *why = QStringLiteral("LSW has no Windows yet; open the manager to install it");
        return ExitCode::Offline;
    }
    if (answers(3s)) {
        return ExitCode::Done;
    }
    if (!parts_->libvirt_open) {
        parts_->libvirt_open = parts_->libvirt.open() == 0;
    }
    const bool running = parts_->libvirt_open && parts_->lifecycle.is_running(record->uuid);
    if (!running) {
        if (!may_start) {
            *why = QStringLiteral("Windows is off");
            return ExitCode::Offline;
        }
        if (!parts_->libvirt_open) {
            *why = QStringLiteral("libvirt is not available, so Windows cannot start");
            return ExitCode::Offline;
        }
        out.progress(QStringLiteral("Starting Windows…"));
        const services::GuestStarter starter(parts_->lifecycle, parts_->settings,
                                             parts_->manager_settings);
        if (starter.start(*record, std::nullopt, nullptr) != 0) {
            out.progress_done();
            const QString& reason = parts_->lifecycle.last_error();
            *why = reason.isEmpty()
                       ? QStringLiteral("Windows did not start; the manager's log says why")
                       : QStringLiteral("Windows did not start: %1").arg(reason);
            return ExitCode::Offline;
        }
    }
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < std::chrono::milliseconds(wait_limit_).count()) {
        out.progress(
            QStringLiteral("Waiting for Windows to answer… %1 s").arg(timer.elapsed() / 1000));
        if (answers(3s)) {
            out.progress_done();
            return ExitCode::Done;
        }
        QCoreApplication::processEvents();
        QThread::msleep(1000);
    }
    out.progress_done();
    *why = QStringLiteral("Windows did not answer within %1 s").arg(wait_limit_.count());
    return ExitCode::Offline;
}

}  // namespace lsw::host::cli
