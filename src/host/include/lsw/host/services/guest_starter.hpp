#pragma once

#include <QtGlobal>
#include <optional>

namespace lsw::host::config {
class ManagerSettings;
class Settings;
struct VmRecord;
}  // namespace lsw::host::config

namespace lsw::host::vm {
class Lifecycle;
}

namespace lsw::host::services {

// Starts the guest the way the manager does: a cold start first rewrites the definition from the
// settings, then libvirt starts it. Before either, the user's own command for it runs, and a start
// is given up when that command fails. The manager and `lsw-manager <area>` share it.
class GuestStarter {
public:
    GuestStarter(vm::Lifecycle& lifecycle, const config::Settings& settings,
                 const config::ManagerSettings& manager_settings);

    [[nodiscard]] bool redefine(const config::VmRecord& record,
                                std::optional<quint32> monitor_refresh_millihz) const;

    [[nodiscard]] int start(const config::VmRecord& record,
                            std::optional<quint32> monitor_refresh_millihz, bool* cold) const;

private:
    vm::Lifecycle& lifecycle_;
    const config::Settings& settings_;
    const config::ManagerSettings& manager_settings_;
};

}  // namespace lsw::host::services
