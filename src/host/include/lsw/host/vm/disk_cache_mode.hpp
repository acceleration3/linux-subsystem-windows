#pragma once

#include <QString>

namespace lsw::host::vm {

// The cache mode of the system disk's <driver>. QEMU opens the image with O_DIRECT for cache='none', and on btrfs a
// file that keeps data checksums fails direct reads with EIO whenever the guest changes the read buffer before the
// checksum is checked (the kernel logs "csum failed ... direct IO failed"), so Windows sees disk errors that are not
// on the disk. Such an image gets cache='writeback' (no O_DIRECT; QEMU still honours the guest's flushes); every other
// image, a btrfs one with NOCOW (no checksums) included, keeps cache='none'.
class DiskCacheMode {
public:
    DiskCacheMode() = delete;

    [[nodiscard]] static QString for_image(const QString& path);
    [[nodiscard]] static QString for_checksums(bool direct_reads_checked);
    [[nodiscard]] static bool checksummed(const QString& path);
};

}
