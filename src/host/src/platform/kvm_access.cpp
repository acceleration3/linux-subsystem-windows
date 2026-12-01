#include "lsw/host/platform/kvm_access.hpp"

#include <cerrno>
#include <cstring>
#include <unistd.h>

namespace lsw::host::platform {

KvmAccess::KvmAccess(QString device) : device_(std::move(device)) {}

std::optional<QString> KvmAccess::problem() const {
    if (::access(device_.toLocal8Bit().constData(), R_OK | W_OK) == 0) {
        return std::nullopt;
    }
    const int error = errno;
    if (error == ENOENT) {
        return QStringLiteral(
                   "Hardware virtualization is not available: %1 does not exist. Turn on SVM "
                   "(AMD) or VT-x (Intel) in the computer's firmware setup (BIOS/UEFI); a firmware "
                   "update often turns it back off. If it is on, load the kvm_amd or kvm_intel "
                   "module.")
            .arg(device_);
    }
    if (error == EACCES || error == EPERM) {
        return QStringLiteral(
                   "Hardware virtualization is not available to you: %1 cannot be opened for "
                   "reading and writing. Add yourself to the kvm group (sudo usermod -aG kvm "
                   "$USER) and log in again.")
            .arg(device_);
    }
    return QStringLiteral("Hardware virtualization is not available: %1 cannot be opened (%2).")
        .arg(device_, QString::fromLocal8Bit(::strerror(error)));
}

}
