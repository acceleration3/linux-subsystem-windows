#include "lsw/host/vm/disk_cache_mode.hpp"

#include <QFileInfo>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/magic.h>
#include <sys/ioctl.h>
#include <sys/vfs.h>
#include <unistd.h>

namespace lsw::host::vm {

QString DiskCacheMode::for_checksums(bool direct_reads_checked) {
    return direct_reads_checked ? QStringLiteral("writeback") : QStringLiteral("none");
}

bool DiskCacheMode::checksummed(const QString& path) {
    // a file not made yet takes its directory's NOCOW flag when it is created
    const QFileInfo info(path);
    const QString subject = info.exists() ? path : info.absolutePath();
    const QByteArray native = subject.toLocal8Bit();
    struct statfs fs = {};
    if (::statfs(native.constData(), &fs) != 0 || static_cast<unsigned long>(fs.f_type) != BTRFS_SUPER_MAGIC) {
        return false;
    }
    const int fd = ::open(native.constData(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        return true;
    }
    int flags = 0;
    const bool read = ::ioctl(fd, FS_IOC_GETFLAGS, &flags) == 0;
    ::close(fd);
    return !read || (flags & FS_NOCOW_FL) == 0;
}

QString DiskCacheMode::for_image(const QString& path) {
    return for_checksums(!path.isEmpty() && checksummed(path));
}

}
