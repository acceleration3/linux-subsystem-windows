#pragma once

#include "lsw/host/services/automation/qmp_channel.hpp"

#include <QUuid>
#include <functional>
#include <optional>

namespace lsw::host::vm {
class Lifecycle;
}

namespace lsw::host::services::automation {

// QMP through libvirt's monitor passthrough to the VM vm() names (nullopt: LSW has none yet).
class LifecycleQmp final : public QmpChannel {
public:
    using VmId = std::function<std::optional<QUuid>()>;

    LifecycleQmp(vm::Lifecycle& lifecycle, VmId vm);

    [[nodiscard]] Answer execute(const QJsonObject& command) override;

private:
    vm::Lifecycle& lifecycle_;
    VmId vm_;
};

}  // namespace lsw::host::services::automation
