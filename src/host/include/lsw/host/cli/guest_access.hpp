#pragma once

#include "lsw/host/cli/output.hpp"

#include <QString>
#include <chrono>
#include <memory>

namespace lsw::host::link {
class AgentRpcClient;
}

namespace lsw::host::config {
struct VmRecord;
}

namespace lsw::host::services::automation {
class QmpChannel;
}

namespace lsw::host::cli {

// "Windows runs and its agent answers", for any area that needs the guest. The local
// implementation starts the guest the way the manager does; a client of the owning manager
// process can replace it later.
class GuestAccess {
public:
    GuestAccess() = default;
    virtual ~GuestAccess() = default;
    GuestAccess(const GuestAccess&) = delete;
    GuestAccess& operator=(const GuestAccess&) = delete;

    [[nodiscard]] virtual link::AgentRpcClient& rpc() = 0;

    // QEMU's monitor of the VM, for what goes around Windows: input and the boot screen.
    [[nodiscard]] virtual services::automation::QmpChannel& qmp() = 0;

    // Done when the agent answers. Offline when it does not and may_start is false, when there
    // is no guest, or when it did not answer in time; why says which.
    [[nodiscard]] virtual ExitCode ensure(bool may_start, Output& out, QString* why) = 0;

    // Whether the agent answers right now, without starting or waiting for anything: a command
    // that works with Windows off asks this to add what only Windows knows.
    [[nodiscard]] virtual bool answers_now() { return false; }
};

class LocalGuestAccess final : public GuestAccess {
public:
    LocalGuestAccess();
    ~LocalGuestAccess() override;

    [[nodiscard]] link::AgentRpcClient& rpc() override;
    [[nodiscard]] services::automation::QmpChannel& qmp() override;
    [[nodiscard]] ExitCode ensure(bool may_start, Output& out, QString* why) override;
    [[nodiscard]] bool answers_now() override;

    [[nodiscard]] QString config_dir() const;
    [[nodiscard]] QString cache_dir() const;
    [[nodiscard]] QString guest_user() const;

    void set_wait_limit(std::chrono::seconds limit) { wait_limit_ = limit; }

private:
    struct Parts;
    [[nodiscard]] bool answers(std::chrono::milliseconds timeout);
    // libvirt's lsw domain, looked up once; nullptr when there is none (or no libvirt).
    [[nodiscard]] const config::VmRecord* record();

    std::unique_ptr<Parts> parts_;
    std::chrono::seconds wait_limit_{std::chrono::minutes(5)};
};

}  // namespace lsw::host::cli
