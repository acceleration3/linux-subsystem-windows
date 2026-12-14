#include "lsw/host/services/guest_starter.hpp"

#include "lsw/base/log.hpp"
#include "lsw/host/config/manager_settings.hpp"
#include "lsw/host/config/settings.hpp"
#include "lsw/host/config/vm_record.hpp"
#include "lsw/host/services/domain_inputs.hpp"
#include "lsw/host/services/guest_commands.hpp"
#include "lsw/host/vm/lifecycle.hpp"

namespace lsw::host::services {

GuestStarter::GuestStarter(vm::Lifecycle& lifecycle, const config::Settings& settings,
                           const config::ManagerSettings& manager_settings)
    : lifecycle_(lifecycle), settings_(settings), manager_settings_(manager_settings) {}

bool GuestStarter::redefine(const config::VmRecord& record,
                            std::optional<quint32> monitor_refresh_millihz) const {
    config::VmRecord sized = record;
    sized.sizing = vm_sizing_from_settings(manager_settings_);
    const vm::DomainXmlInputs inputs =
        domain_inputs_from_settings(settings_, manager_settings_, monitor_refresh_millihz);
    return lifecycle_.redefine(sized, inputs) == 0;
}

int GuestStarter::start(const config::VmRecord& record,
                        std::optional<quint32> monitor_refresh_millihz, bool* cold) const {
    const bool was_off = !lifecycle_.is_running(record.uuid);
    if (cold != nullptr) {
        *cold = was_off;
    }
    // Before anything asks for KVM: the command may be what makes it available.
    if (QString why; was_off && !GuestCommands(manager_settings_).before_start(&why)) {
        return lifecycle_.refuse_start(why);
    }
    if (was_off && record.first_boot_done && !redefine(record, monitor_refresh_millihz)) {
        LSW_WARN("start: the definition could not be rewritten from the settings; starting the one "
                 "libvirt has");
    }
    return lifecycle_.start(record.uuid, record.first_boot_done);
}

}  // namespace lsw::host::services
