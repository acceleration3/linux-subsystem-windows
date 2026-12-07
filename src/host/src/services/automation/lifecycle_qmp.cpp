#include "lsw/host/services/automation/lifecycle_qmp.hpp"

#include "lsw/host/vm/lifecycle.hpp"

#include <utility>

namespace lsw::host::services::automation {

LifecycleQmp::LifecycleQmp(vm::Lifecycle& lifecycle, VmId vm)
    : lifecycle_(lifecycle), vm_(std::move(vm)) {}

QmpChannel::Answer LifecycleQmp::execute(const QJsonObject& command) {
    Answer answer;
    const auto uuid = vm_();
    if (!uuid) {
        answer.state = Answer::State::Off;
        answer.error = QStringLiteral("LSW has no Windows VM yet");
        return answer;
    }
    if (!lifecycle_.is_running(*uuid)) {
        answer.state = Answer::State::Off;
        answer.error = QStringLiteral("the VM is off");
        return answer;
    }
    QString why;
    if (auto value = lifecycle_.qmp(*uuid, command, &why)) {
        answer.state = Answer::State::Done;
        answer.value = std::move(*value);
        return answer;
    }
    answer.error = why;
    return answer;
}

}  // namespace lsw::host::services::automation
