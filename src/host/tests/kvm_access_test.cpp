#include "lsw/host/platform/kvm_access.hpp"

#include <QFile>
#include <QTemporaryDir>
#include <cstdio>
#include <unistd.h>

using lsw::host::platform::KvmAccess;

namespace {

int g_failures = 0;

void check(bool ok, const char* label) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", label);
    if (!ok) {
        ++g_failures;
    }
}

QString make_device(const QTemporaryDir& dir, QFileDevice::Permissions permissions) {
    const QString path = dir.filePath(QStringLiteral("kvm"));
    QFile file(path);
    (void)file.open(QIODevice::WriteOnly);
    file.close();
    (void)QFile::setPermissions(path, permissions);
    return path;
}

}

int main() {
    QTemporaryDir dir;

    const QString missing = dir.filePath(QStringLiteral("absent"));
    const auto gone = KvmAccess{missing}.problem();
    check(gone.has_value(), "a missing device is a problem");
    check(gone && gone->contains(missing), "the missing device's problem names the device");
    check(gone && gone->contains(QStringLiteral("SVM")) && gone->contains(QStringLiteral("VT-x")),
          "the missing device's problem says to turn on SVM or VT-x");
    check(gone && gone->contains(QStringLiteral("kvm_amd")),
          "the missing device's problem names the kvm module");

    const QString usable =
        make_device(dir, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    check(!KvmAccess{usable}.problem().has_value(), "a readable, writable device is no problem");

    if (::geteuid() != 0) {
        const QString locked = make_device(dir, QFileDevice::ReadOwner);
        const auto denied = KvmAccess{locked}.problem();
        check(denied.has_value(), "a device that cannot be written is a problem");
        check(denied && denied->contains(QStringLiteral("kvm group")),
              "the unwritable device's problem says to join the kvm group");
    }

    return g_failures == 0 ? 0 : 1;
}
