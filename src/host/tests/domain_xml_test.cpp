#include "lsw/host/config/manager_settings.hpp"
#include "lsw/host/platform/host_memory.hpp"
#include "lsw/host/vm/disk_cache_mode.hpp"
#include "lsw/host/vm/domain_xml_builder.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDomDocument>
#include <QHash>
#include <QStringList>
#include <QTemporaryDir>
#include <QUuid>
#include <QVector>
#include <cstdio>
#include <cstdlib>
#include <fcntl.h>
#include <linux/fs.h>
#include <linux/magic.h>
#include <sys/ioctl.h>
#include <sys/vfs.h>
#include <unistd.h>

using lsw::host::config::HostShare;
using lsw::host::config::ManagerSettings;
using lsw::host::config::VmRecord;
using lsw::host::vm::DiskCacheMode;
using lsw::host::vm::DomainShare;
using lsw::host::vm::DomainXmlBuilder;
using lsw::host::vm::DomainXmlInputs;

namespace {

int g_failures = 0;

void check(bool ok, const char* label) {
    std::printf("%s %s\n", ok ? "ok  " : "FAIL", label);
    if (!ok) {
        ++g_failures;
    }
}

QDomDocument parse(const QString& xml, const char* label) {
    QDomDocument doc;
    const QDomDocument::ParseResult parsed = doc.setContent(xml);
    if (!parsed) {
        std::printf("       line %lld: %s\n", static_cast<long long>(parsed.errorLine),
                    qPrintable(parsed.errorMessage));
    }
    check(static_cast<bool>(parsed), label);
    return doc;
}

QStringList qemu_args(const QDomDocument& doc) {
    QStringList out;
    const QDomNodeList args = doc.elementsByTagName(QStringLiteral("qemu:arg"));
    for (int i = 0; i < args.count(); ++i) {
        out << args.at(i).toElement().attribute(QStringLiteral("value"));
    }
    return out;
}

QStringList args_after(const QStringList& args, const QString& flag, const QString& prefix) {
    QStringList out;
    for (qsizetype i = 0; i + 1 < args.size(); ++i) {
        if (args.at(i) == flag && args.at(i + 1).startsWith(prefix)) {
            out << args.at(i + 1);
        }
    }
    return out;
}

QString qemu_env(const QDomDocument& doc, const QString& name) {
    const QDomNodeList envs = doc.elementsByTagName(QStringLiteral("qemu:env"));
    for (int i = 0; i < envs.count(); ++i) {
        const QDomElement e = envs.at(i).toElement();
        if (e.attribute(QStringLiteral("name")) == name) {
            return e.attribute(QStringLiteral("value"));
        }
    }
    return {};
}

QVector<QDomElement> disks(const QDomDocument& doc, const QString& device) {
    QVector<QDomElement> out;
    const QDomNodeList all = doc.elementsByTagName(QStringLiteral("disk"));
    for (int i = 0; i < all.count(); ++i) {
        const QDomElement e = all.at(i).toElement();
        if (e.attribute(QStringLiteral("device")) == device) {
            out << e;
        }
    }
    return out;
}

QString fixed_definition(const DomainXmlInputs& inputs) {
    const QByteArray runtime = qgetenv("XDG_RUNTIME_DIR");
    qputenv("XDG_RUNTIME_DIR", "/run/lsw-test");
    VmRecord vm;
    vm.uuid = QUuid(QStringLiteral("6f1c2a54-9d3e-4b7a-8c15-0e2f4a6b8d90"));
    vm.name = QStringLiteral("lsw");
    vm.vsock_cid = 100;
    vm.sizing.cpu_cores = 4;
    vm.sizing.memory_mib = 8192;
    vm.disk_path = QStringLiteral("/var/lib/lsw-test/lsw.qcow2");
    vm.nvram_path = QStringLiteral("/var/lib/lsw-test/nvram.fd");
    vm.install_media_path = QStringLiteral("/var/lib/lsw-test/install.qcow2");
    vm.payload_iso_path = QStringLiteral("/var/lib/lsw-test/payload.iso");
    const QString xml = DomainXmlBuilder::build(vm, inputs);
    qputenv("XDG_RUNTIME_DIR", runtime);
    return xml;
}

QString digest(const QString& text) {
    return QString::fromLatin1(
        QCryptographicHash::hash(text.toUtf8(), QCryptographicHash::Sha256).toHex());
}

QString user_net(const QString& xml) {
    return args_after(qemu_args(parse(xml, "the definition parses")), QStringLiteral("-netdev"),
                      QStringLiteral("user,"))
        .join(QLatin1Char('|'));
}

void check_network() {
    using lsw::host::config::PortForward;
    const QString own = QStringLiteral(
        "user,id=lsw-net,hostfwd=tcp:127.0.0.1:5102-:5102,hostfwd=tcp:127.0.0.1:5103-:5103,"
        "hostfwd=tcp:127.0.0.1:5445-:445");
    const QString plain = fixed_definition(DomainXmlInputs{});
    check(digest(plain) ==
              QStringLiteral("3391518739919705dde091e39eaada225a37ee689c528bd7bb504f5f85157fef"),
          "with the network settings untouched the definition is byte for byte the one from "
          "before there were any");
    check(user_net(plain) == own, "untouched, the user network forwards LSW's three ports only");

    DomainXmlInputs forwarded;
    forwarded.forwards = {
        {PortForward::Protocol::Tcp, 8080, 80, false},
        {PortForward::Protocol::Udp, 47998, 47998, true},
        {PortForward::Protocol::Tcp, 47989, 47989, true},
    };
    const QString with_forwards = fixed_definition(forwarded);
    check(user_net(with_forwards) ==
              own +
                  QStringLiteral(",hostfwd=tcp:127.0.0.1:8080-:80,hostfwd=udp:0.0.0.0:47998-:47998,"
                                 "hostfwd=tcp:0.0.0.0:47989-:47989"),
          "each forwarded port follows LSW's own on the one user network, in order");
    check(with_forwards.contains(QStringLiteral("hostfwd=tcp:127.0.0.1:8080-:80")),
          "a port for this computer only listens on the loopback address");
    check(with_forwards.contains(QStringLiteral("hostfwd=udp:0.0.0.0:47998-:47998")),
          "a port reachable from the network listens on every address, with its protocol");
    const QDomDocument forwarded_doc = parse(with_forwards, "the definition with forwards parses");
    const QStringList forwarded_args = qemu_args(forwarded_doc);
    check(args_after(forwarded_args, QStringLiteral("-device"), QStringLiteral("e1000e,")).size() ==
                  1 &&
              forwarded_doc.elementsByTagName(QStringLiteral("interface")).isEmpty(),
          "forwarding ports adds no network adapter");
    QString without_forwards = with_forwards;
    without_forwards.remove(QStringLiteral(",hostfwd=tcp:127.0.0.1:8080-:80,hostfwd=udp:0.0.0.0:"
                                           "47998-:47998,hostfwd=tcp:0.0.0.0:47989-:47989"));
    check(without_forwards == plain, "and changes nothing else in the definition");

    DomainXmlInputs bridged = forwarded;
    bridged.bridge = QStringLiteral("br-test");
    const QString with_bridge = fixed_definition(bridged);
    const QDomDocument bridged_doc = parse(with_bridge, "the bridged definition parses");
    const QDomNodeList interfaces = bridged_doc.elementsByTagName(QStringLiteral("interface"));
    const QDomElement nic = interfaces.at(0).toElement();
    check(interfaces.count() == 1 &&
              nic.attribute(QStringLiteral("type")) == QStringLiteral("bridge") &&
              nic.parentNode().nodeName() == QStringLiteral("devices"),
          "bridged, the guest has one libvirt adapter of type bridge among its devices");
    check(nic.firstChildElement(QStringLiteral("source")).attribute(QStringLiteral("bridge")) ==
              QStringLiteral("br-test"),
          "it joins the chosen bridge");
    check(nic.firstChildElement(QStringLiteral("model")).attribute(QStringLiteral("type")) ==
              QStringLiteral("e1000e"),
          "it is an e1000e, which Windows drives without extra drivers");
    const QString mac =
        nic.firstChildElement(QStringLiteral("mac")).attribute(QStringLiteral("address"));
    check(mac == QStringLiteral("52:54:00:6b:8d:90"),
          "its address is fixed by the machine's identity, so Windows sees the same adapter on "
          "every start");
    check(
        user_net(with_bridge) == user_net(with_forwards) &&
            args_after(qemu_args(bridged_doc), QStringLiteral("-device"), QStringLiteral("e1000e,"))
                    .value(0) ==
                QStringLiteral("e1000e,netdev=lsw-net,id=lsw-nic,bus=pcie.0,addr=0x10"),
        "bridged, the user network adapter with LSW's own ports and the forwards stays");
    QString without_bridge = with_bridge;
    const qsizetype from = without_bridge.indexOf(QStringLiteral("\n    <interface"));
    const qsizetype to = without_bridge.indexOf(QStringLiteral("</interface>"));
    without_bridge.remove(from, to + QStringLiteral("</interface>").size() - from);
    check(from > 0 && to > from && without_bridge == with_forwards,
          "the bridged adapter is the only difference from the shared network");

    DomainXmlInputs unusable = forwarded;
    unusable.bridge.clear();
    check(fixed_definition(unusable) == with_forwards,
          "without a bridge the guest can join, the definition is the shared network's");

    DomainXmlInputs odd;
    odd.bridge = QStringLiteral("br'<&>");
    const QDomDocument odd_doc =
        parse(fixed_definition(odd), "a bridge name with XML specials parses");
    check(odd_doc.elementsByTagName(QStringLiteral("source")).count() > 0 &&
              odd_doc.elementsByTagName(QStringLiteral("interface"))
                      .at(0)
                      .firstChildElement(QStringLiteral("source"))
                      .attribute(QStringLiteral("bridge")) == QStringLiteral("br'<&>"),
          "and survives intact");
}

void check_inbox_devices(const QDomDocument& doc) {
    const QVector<QDomElement> system = disks(doc, QStringLiteral("disk"));
    const QDomElement target = system.value(0).firstChildElement(QStringLiteral("target"));
    check(system.size() == 1 && target.attribute(QStringLiteral("bus")) == QStringLiteral("nvme")
              && target.attribute(QStringLiteral("dev")) == QStringLiteral("nvme0n1"),
          "the one system disk is on NVMe");
    bool nvme_controller = false;
    const QDomNodeList controllers = doc.elementsByTagName(QStringLiteral("controller"));
    for (int i = 0; i < controllers.count(); ++i) {
        nvme_controller = nvme_controller
                          || controllers.at(i).toElement().attribute(QStringLiteral("type"))
                                 == QStringLiteral("nvme");
    }
    check(nvme_controller, "there is an NVMe controller for it");
    check(!system.value(0).firstChildElement(QStringLiteral("serial")).text().isEmpty(),
          "the NVMe disk has the serial libvirt requires");

    const QVector<QDomElement> cdroms = disks(doc, QStringLiteral("cdrom"));
    bool sata_only = cdroms.size() == 2;
    for (const QDomElement& cdrom : cdroms) {
        sata_only = sata_only
                    && cdrom.firstChildElement(QStringLiteral("target")).attribute(
                           QStringLiteral("bus")) == QStringLiteral("sata");
    }
    check(sata_only, "two SATA CDs: the Windows ISO and the payload, no driver ISO");

    const QStringList args = qemu_args(doc);
    const QStringList nics = args_after(args, QStringLiteral("-device"), QStringLiteral("e1000e,"));
    check(nics.size() == 1 && nics.value(0).contains(QStringLiteral("netdev=lsw-net")),
          "the NIC is an e1000e on the user-net backend");
    check(args_after(args, QStringLiteral("-netdev"), QStringLiteral("user,id=lsw-net,"))
                  .value(0)
                  .contains(QStringLiteral("hostfwd=tcp:127.0.0.1:5102-:5102")),
          "the agent's port is forwarded");
    check(doc.elementsByTagName(QStringLiteral("interface")).isEmpty(),
          "libvirt adds no NIC of its own");
    check(doc.elementsByTagName(QStringLiteral("rng")).isEmpty(), "no RNG device");
    const QDomNodeList balloons = doc.elementsByTagName(QStringLiteral("memballoon"));
    check(balloons.count() == 1 &&
              balloons.at(0).toElement().attribute(QStringLiteral("model")) ==
                  QStringLiteral("virtio") &&
              balloons.at(0).toElement().attribute(QStringLiteral("autodeflate")) ==
                  QStringLiteral("on") &&
              balloons.at(0)
                      .firstChildElement(QStringLiteral("stats"))
                      .attribute(QStringLiteral("period")) == QStringLiteral("5"),
          "the guest has a virtio balloon that reports its memory and gives it back when Windows "
          "runs short");
    check(doc.elementsByTagName(QStringLiteral("vsock")).isEmpty(), "no vsock device");
    check(doc.elementsByTagName(QStringLiteral("iothreads")).isEmpty(), "no iothreads");
    const QString all_text = doc.toString();
    check(!all_text.contains(QStringLiteral("virtio-win"), Qt::CaseInsensitive)
              && !all_text.contains(QStringLiteral("bus='virtio'"))
              && !all_text.contains(QStringLiteral("bus=\"virtio\"")),
          "nothing of virtio-win and no virtio bus device");
}

QString video_model(const QDomDocument& doc) {
    const QDomNodeList videos = doc.elementsByTagName(QStringLiteral("video"));
    if (videos.count() != 1) {
        return QStringLiteral("<%1 video elements>").arg(videos.count());
    }
    return videos.at(0)
        .toElement()
        .firstChildElement(QStringLiteral("model"))
        .attribute(QStringLiteral("type"));
}


QDomElement system_disk_driver(const QDomDocument& doc) {
    const QDomNodeList disks = doc.elementsByTagName(QStringLiteral("disk"));
    for (int i = 0; i < disks.count(); ++i) {
        const QDomElement disk = disks.at(i).toElement();
        if (disk.firstChildElement(QStringLiteral("target")).attribute(QStringLiteral("dev")) == QStringLiteral("nvme0n1")) {
            return disk.firstChildElement(QStringLiteral("driver"));
        }
    }
    return {};
}

void check_boot_display() {
    DomainXmlInputs inputs;
    const QStringList none = qemu_args(parse(fixed_definition(inputs), "a definition with no boot socket parses"));
    check(!none.contains(QStringLiteral("-vnc")) && none.filter(QStringLiteral("ramfb")).isEmpty(),
          "without a boot socket the guest has no boot screen (an agent that does not keep its monitor off)");

    inputs.boot_socket = QStringLiteral("/run/user/1000/a,b/lsw-boot.sock");
    const QStringList with = qemu_args(parse(fixed_definition(inputs), "a definition with a boot screen parses"));
    check(args_after(with, QStringLiteral("-device"), QStringLiteral("ramfb")) ==
              QStringList{QStringLiteral("ramfb,id=lsw-boot")},
          "a boot socket gives the guest one ramfb boot framebuffer");
    check(args_after(with, QStringLiteral("-vnc"), QString()) ==
              QStringList{QStringLiteral("unix:/run/user/1000/a,,b/lsw-boot.sock,display=lsw-boot")},
          "its VNC server listens on the socket, with commas doubled, and shows the ramfb console, not the GPU's");
    qsizetype gpu = -1;
    for (qsizetype i = 0; i < with.size(); ++i) {
        if (with.at(i).startsWith(QStringLiteral("virtio-gpu-av-pci,"))) {
            gpu = i;
            break;
        }
    }
    check(gpu >= 0 && with.indexOf(QStringLiteral("ramfb,id=lsw-boot")) > gpu,
          "the boot screen comes after the paravirtual GPU, so the GPU stays QEMU's first console");

    inputs.install_display = true;
    const QStringList install = qemu_args(parse(fixed_definition(inputs), "a setup definition parses"));
    check(install.filter(QStringLiteral("ramfb")).isEmpty() && !install.contains(QStringLiteral("-vnc")),
          "Windows setup has its VGA and libvirt's VNC, and no boot screen besides");
}

void check_disk_cache() {
    DomainXmlInputs inputs;
    const QDomElement plain =
        system_disk_driver(parse(fixed_definition(inputs), "a definition with no disk cache given is well-formed"));
    check(plain.attribute(QStringLiteral("cache")) == QStringLiteral("none") &&
              plain.attribute(QStringLiteral("io")) == QStringLiteral("threads"),
          "with no disk cache given, the system disk keeps cache='none' io='threads'");
    inputs.disk_cache = QStringLiteral("writeback");
    const QDomElement buffered =
        system_disk_driver(parse(fixed_definition(inputs), "a definition with cache writeback is well-formed"));
    check(buffered.attribute(QStringLiteral("cache")) == QStringLiteral("writeback") &&
              buffered.attribute(QStringLiteral("io")) == QStringLiteral("threads"),
          "the disk cache given lands on the system disk's driver, io='threads' with it");

    check(DiskCacheMode::for_checksums(true) == QStringLiteral("writeback"),
          "an image whose direct reads are checked against data checksums gets cache='writeback'");
    check(DiskCacheMode::for_checksums(false) == QStringLiteral("none"), "any other image keeps cache='none'");
    check(DiskCacheMode::for_image(QString()) == QStringLiteral("none"), "no disk path: cache='none'");
    check(DiskCacheMode::for_image(QStringLiteral("/proc/self/status")) == QStringLiteral("none"),
          "a file on a filesystem other than btrfs keeps cache='none'");

    QTemporaryDir dir(QStringLiteral("disk-cache-XXXXXX"));
    struct statfs fs = {};
    if (!dir.isValid() || ::statfs(dir.path().toLocal8Bit().constData(), &fs) != 0 ||
        static_cast<unsigned long>(fs.f_type) != BTRFS_SUPER_MAGIC) {
        std::printf("skip btrfs disk cache checks: the working directory is not on btrfs, nothing judged\n");
        return;
    }
    const QString checked = dir.filePath(QStringLiteral("checked.qcow2"));
    const QString nocow = dir.filePath(QStringLiteral("nocow.qcow2"));
    const int dir_fd = ::open(dir.path().toLocal8Bit().constData(), O_RDONLY | O_CLOEXEC);
    int dir_flags = 0;
    const bool dir_nocow = dir_fd >= 0 && ::ioctl(dir_fd, FS_IOC_GETFLAGS, &dir_flags) == 0 && (dir_flags & FS_NOCOW_FL) != 0;
    if (dir_fd >= 0) {
        ::close(dir_fd);
    }
    if (dir_nocow) {
        std::printf("skip btrfs disk cache checks: the working directory is NOCOW, nothing judged\n");
        return;
    }
    check(DiskCacheMode::for_image(checked) == QStringLiteral("writeback"),
          "an image not made yet in a btrfs directory with checksums gets cache='writeback'");
    const int checked_fd = ::open(checked.toLocal8Bit().constData(), O_CREAT | O_WRONLY | O_CLOEXEC, 0600);
    check(checked_fd >= 0 && ::write(checked_fd, "x", 1) == 1, "a btrfs file with checksums can be made");
    if (checked_fd >= 0) {
        ::close(checked_fd);
    }
    check(DiskCacheMode::for_image(checked) == QStringLiteral("writeback"),
          "a btrfs image file with data checksums gets cache='writeback'");
    const int nocow_fd = ::open(nocow.toLocal8Bit().constData(), O_CREAT | O_RDONLY | O_CLOEXEC, 0600);
    int flags = 0;
    const bool made_nocow = nocow_fd >= 0 && ::ioctl(nocow_fd, FS_IOC_GETFLAGS, &flags) == 0 &&
                            (flags |= FS_NOCOW_FL, ::ioctl(nocow_fd, FS_IOC_SETFLAGS, &flags) == 0);
    if (nocow_fd >= 0) {
        ::close(nocow_fd);
    }
    check(made_nocow, "an empty btrfs file can be made NOCOW");
    check(DiskCacheMode::for_image(nocow) == QStringLiteral("none"),
          "a NOCOW btrfs image (no data checksums) keeps cache='none'");
}

}

int main(int argc, char** argv) {
    QCoreApplication app{argc, argv};

    check(DomainXmlBuilder::xml_escape(QStringLiteral("a&b<c>d\"e'f")) ==
              QStringLiteral("a&amp;b&lt;c&gt;d&quot;e&apos;f"),
          "xml_escape covers all five XML specials");
    check(DomainXmlBuilder::xml_escape(QStringLiteral("/home/ünïcode/plain")) ==
              QStringLiteral("/home/ünïcode/plain"),
          "xml_escape leaves ordinary text alone");

    QHash<QString, QString> vars;
    vars.insert(QStringLiteral("a"), QStringLiteral("{{b}}"));
    vars.insert(QStringLiteral("b"), QStringLiteral("B"));
    check(DomainXmlBuilder::render_template(QStringLiteral("<{{a}}|{{b}}|{{c}}>"), vars) ==
              QStringLiteral("<{{b}}|B|{{c}}>"),
          "render_template substitutes once and leaves unknown placeholders");

    VmRecord vm;
    vm.uuid = QUuid::createUuid();
    vm.name = QStringLiteral("lsw");
    vm.vsock_cid = 100;
    vm.disk_path = QStringLiteral("/home/o'brien/disks/lsw.qcow2");
    vm.nvram_path = QStringLiteral("/tmp/nvram.fd");
    vm.iso_path = QStringLiteral("/tmp/windows.iso");
    vm.install_media_path = QStringLiteral("/tmp/lsw-install.qcow2");
    vm.payload_iso_path = QStringLiteral("/tmp/payload.iso");
    DomainXmlInputs inputs;
    const QString hostile = QStringLiteral("/home/me/Tom's & Jerry's <stuff>");
    inputs.shares.push_back(DomainShare{QStringLiteral("z"), hostile, true});

    inputs.qemu_binary = QStringLiteral("/opt/o'av/qemu/qemu-system-x86_64");
    inputs.qemu_module_dir = QStringLiteral("/opt/o'av/qemu");
    inputs.qemu_data_dir = QStringLiteral("/opt/o'av/qemu/share");
    inputs.executor = QStringLiteral("/opt/a,b/libav_executor.so");
    inputs.d3d_lib_dir = QStringLiteral("/opt/av & d3d/lib");
    inputs.shader_cache_dir = QStringLiteral("/home/o'brien/.cache/lsw/shader-cache");
    inputs.host_gpu_uuid = QStringLiteral("01234567-89ab-cdef-0123-456789abcdef");
    inputs.render_only_gpu_uuids = {QStringLiteral("fedcba98-7654-3210-fedc-ba9876543210")};
    inputs.host_window_mib = 4096;
    inputs.vram_reserve_mib = 2048;
    inputs.display_modes = QStringLiteral("2560x1440,1920x1080");
    inputs.avgpu_log = QStringLiteral("/home/o'brien/.local/share/lsw/logs/lsw-avgpu.log");
    inputs.export_socket = QStringLiteral("/run/user/1000/o'b,c-export.sock");

    const QString xml = DomainXmlBuilder::build(vm, inputs);
    const QDomDocument doc = parse(xml, "a definition with hostile paths is well-formed XML");

    const QDomElement fs = doc.elementsByTagName(QStringLiteral("filesystem")).at(0).toElement();
    check(fs.firstChildElement(QStringLiteral("source")).attribute(QStringLiteral("dir")) ==
              hostile,
          "the share path reads back exactly");
    check(!fs.firstChildElement(QStringLiteral("readonly")).isNull(),
          "a read-only share is marked readonly");

    bool disk_found = false;
    const QDomNodeList sources = doc.elementsByTagName(QStringLiteral("source"));
    for (int i = 0; i < sources.count(); ++i) {
        if (sources.at(i).toElement().attribute(QStringLiteral("file")) == vm.disk_path) {
            disk_found = true;
        }
    }
    check(disk_found, "the disk path with an apostrophe reads back exactly");
    check(!xml.contains(QStringLiteral("{{")), "no placeholder is left unsubstituted");

    check(doc.elementsByTagName(QStringLiteral("emulator")).at(0).toElement().text() ==
              inputs.qemu_binary,
          "the emulator is accel-virt's QEMU, read back exactly");
    check(qemu_env(doc, QStringLiteral("QEMU_MODULE_DIR")) == inputs.qemu_module_dir,
          "QEMU_MODULE_DIR is passed, read back exactly");
    check(qemu_env(doc, QStringLiteral("AV_D3D_PATH")) == inputs.d3d_lib_dir,
          "AV_D3D_PATH is passed, read back exactly");
    for (const char* cache :
         {"MESA_SHADER_CACHE_DIR", "__GL_SHADER_DISK_CACHE_PATH", "DXVK_SHADER_CACHE_PATH",
          "VKD3D_SHADER_CACHE_PATH", "NEO_CACHE_DIR", "AMD_COMGR_CACHE_DIR"}) {
        check(qemu_env(doc, QLatin1String(cache)) == inputs.shader_cache_dir,
              "every shader cache the host runtimes keep is in the shader cache directory, not in "
              "the "
              "domain's private XDG_CACHE_HOME that libvirt deletes when the VM stops");
    }
    check(qemu_env(doc, QStringLiteral("NEO_CACHE_PERSISTENT")) == QStringLiteral("1"),
          "Intel's OpenCL compiler keeps its cache across runs");
    check(qemu_env(doc, QStringLiteral("__GL_SHADER_DISK_CACHE_SKIP_CLEANUP")) ==
              QStringLiteral("1"),
          "NVIDIA's shader cache is not pruned to its small default size");
    check(!qemu_env(doc, QStringLiteral("MESA_SHADER_CACHE_MAX_SIZE")).isEmpty(),
          "Mesa's shader cache is given room for every API and GPU sharing it");
    {
        const QStringList all = qemu_args(doc);
        check(all.count(QStringLiteral("-L")) == 1 &&
                  args_after(all, QStringLiteral("-L"), QString{}).value(0) ==
                      inputs.qemu_data_dir,
              "an installed QEMU's data directory is passed once as -L, read back exactly");
    }

    const QDomElement backing =
        doc.elementsByTagName(QStringLiteral("memoryBacking")).at(0).toElement();
    check(
        backing.firstChildElement(QStringLiteral("source")).attribute(QStringLiteral("type")) ==
                QStringLiteral("memfd") &&
            backing.firstChildElement(QStringLiteral("access")).attribute(QStringLiteral("mode")) ==
                QStringLiteral("shared"),
        "guest RAM is a shared memfd");

    check(video_model(doc) == QStringLiteral("none"), "steady state has no emulated adapter");

    const QStringList args = qemu_args(doc);
    const QStringList gpus =
        args_after(args, QStringLiteral("-device"), QStringLiteral("virtio-gpu-av-pci,"));
    check(gpus.size() == 2, "one display adapter and one render-only adapter");
    const QString display = gpus.value(0);
    check(display.startsWith(QStringLiteral("virtio-gpu-av-pci,id=lsw-gpu,bus=pcie.0,addr=0x11,")),
          "the display adapter has the stable id and its own PCI slot");
    check(DomainXmlBuilder::gpu_device_id() == QStringLiteral("lsw-gpu"),
          "the id the QMP path uses is the one the device has");
    check(display.contains(QStringLiteral(",host-gpu=01234567-89ab-cdef-0123-456789abcdef,")),
          "the display adapter is bound by UUID");
    check(display.contains(QStringLiteral(",executor=/opt/a,,b/libav_executor.so,")),
          "a comma in the executor path is doubled for QEMU");
    check(display.contains(QStringLiteral(",max_outputs=1,")), "one output");
    check(display.contains(QStringLiteral(",vectors=11,hostmem=4096M,")),
          "MSI-X vectors and the host window");
    check(display.contains(QStringLiteral(",hostmem=4096M,vram-reserve=2048")),
          "the display adapter keeps 2048 MiB of VRAM for the host");
    check(!xml.contains(QStringLiteral("renderer")), "no device is given a renderer");
    check(display.endsWith(QStringLiteral(",modes=2560x1440,,1920x1080")),
          "the mode list's commas are doubled for QEMU");
    check(!display.contains(QStringLiteral("display=off")), "the display adapter displays");
    check(display.contains(QStringLiteral(",export-socket=/run/user/1000/o'b,,c-export.sock,")),
          "the display adapter has the export socket, its comma doubled for QEMU");
    check(xml.count(QStringLiteral("export-socket=")) == 1, "and no other adapter has one");
    const QString render_only = gpus.value(1);
    check(render_only.startsWith(
              QStringLiteral("virtio-gpu-av-pci,id=lsw-gpu-1,bus=pcie.0,addr=0x12,")),
          "the render-only adapter takes the next slot");
    check(render_only.contains(QStringLiteral(",host-gpu=fedcba98-7654-3210-fedc-ba9876543210,")) &&
              render_only.contains(QStringLiteral(",display=off,")) &&
              render_only.contains(QStringLiteral(",hostmem=4096M")) &&
              !render_only.contains(QStringLiteral("modes=")),
          "the render-only adapter is display=off on its own GPU");
    check(render_only.contains(QStringLiteral(",vram-reserve=2048")),
          "the render-only adapter gets the same reserve");
    check(!xml.contains(QStringLiteral("hybrid=")), "hybrid graphics are off unless asked for");
    {
        DomainXmlInputs hybrid = inputs;
        hybrid.hybrid_graphics = true;
        const QString hybrid_xml = DomainXmlBuilder::build(vm, hybrid);
        const QStringList hybrid_gpus =
            args_after(qemu_args(parse(hybrid_xml, "a hybrid definition is well-formed XML")),
                       QStringLiteral("-device"), QStringLiteral("virtio-gpu-av-pci,"));
        check(hybrid_gpus.value(0).contains(QStringLiteral(",hybrid=integrated")),
              "with hybrid graphics the display adapter is the integrated one");
        check(hybrid_gpus.value(1).contains(QStringLiteral(",hybrid=discrete")),
              "and the render-only adapter is the discrete one");
        check(hybrid_xml.count(QStringLiteral("hybrid=")) == 2,
              "no other adapter has the property");
        DomainXmlInputs alone = hybrid;
        alone.render_only_gpu_uuids.clear();
        check(!DomainXmlBuilder::build(vm, alone).contains(QStringLiteral("hybrid=")),
              "a single adapter is not hybrid");
    }
    {
        DomainXmlInputs automatic = inputs;
        automatic.vram_reserve_mib = 0;
        check(!DomainXmlBuilder::build(vm, automatic).contains(QStringLiteral("vram-reserve")),
              "Auto leaves the property out");
    }

    check(args_after(args, QStringLiteral("-chardev"), QStringLiteral("file,id=avgpu-log,path="))
                  .value(0) == QStringLiteral("file,id=avgpu-log,path=") + inputs.avgpu_log + QStringLiteral(",append=on"),
          "the driver log's chardev appends to the log file");
    check(args_after(args, QStringLiteral("-device"), QStringLiteral("isa-debugcon,")).value(0) ==
              QStringLiteral("isa-debugcon,iobase=0x402,chardev=avgpu-log"),
          "the debug console listens on port 0x402");

    check(doc.elementsByTagName(QStringLiteral("shmem")).isEmpty(),
          "the domain has no shmem device");
    check(!xml.contains(QStringLiteral("rvk")), "nothing of the render server is left");

    check_inbox_devices(doc);
    check(doc.elementsByTagName(QStringLiteral("graphics")).isEmpty(),
          "steady-state VMs have no VNC or desktop readback backend");

    DomainXmlInputs install = inputs;
    install.install_display = true;
    install.shares.clear();
    install.render_only_gpu_uuids.clear();
    install.display_modes.clear();
    install.host_gpu_uuid.clear();
    install.qemu_data_dir.clear();
    const QDomDocument install_doc =
        parse(DomainXmlBuilder::build(vm, install), "the install definition is well-formed XML");
    check(video_model(install_doc) == QStringLiteral("vga"),
          "the install definition has a VGA adapter");
    check(install_doc.elementsByTagName(QStringLiteral("graphics")).count() == 1 &&
              install_doc.elementsByTagName(QStringLiteral("graphics")).at(0).toElement()
                  .attribute(QStringLiteral("type")) == QStringLiteral("vnc"),
          "Windows setup keeps the plain VGA VNC console until WGC is available");
    check(!DomainXmlBuilder::build(vm, install).contains(QStringLiteral("hostmem=")),
          "Windows setup reserves no host window");
    check(install_doc.elementsByTagName(QStringLiteral("video"))
                  .at(0)
                  .firstChildElement(QStringLiteral("model"))
                  .attribute(QStringLiteral("primary")) == QStringLiteral("yes"),
          "the VGA is the primary display");
    const QStringList install_gpus = args_after(qemu_args(install_doc), QStringLiteral("-device"),
                                                QStringLiteral("virtio-gpu-av-pci,"));
    check(install_gpus.size() == 1, "the GPU device is present during setup");
    check(!install_gpus.value(0).contains(QStringLiteral("export-socket=")),
          "nothing is mirrored during setup, so there is no export socket");
    DomainXmlInputs unsocketed = inputs;
    unsocketed.export_socket.clear();
    check(!DomainXmlBuilder::build(vm, unsocketed).contains(QStringLiteral("export-socket")),
          "without a runtime directory there is no export socket");
    check(install_gpus.value(0).contains(QStringLiteral(",host-gpu=auto,")),
          "no UUID is host-gpu=auto");
    check(!install_gpus.value(0).contains(QStringLiteral("modes=")),
          "no modes leave the option out");
    check(!install_gpus.value(0).contains(QStringLiteral("refresh=")),
          "no refresh leaves the option out, and the device keeps its own 60 Hz");
    check(install_gpus.value(0).contains(QStringLiteral(",max_outputs=0")) &&
              !install_gpus.value(0).contains(QStringLiteral("max_outputs=1")),
          "during setup the GPU has no outputs, so the VNC console is the VGA's");
    {
        DomainXmlInputs with_modes = install;
        with_modes.display_modes = QStringLiteral("1920x1080");
        const QStringList with_modes_gpus =
            args_after(qemu_args(parse(DomainXmlBuilder::build(vm, with_modes), "")),
                       QStringLiteral("-device"), QStringLiteral("virtio-gpu-av-pci,"));
        check(!with_modes_gpus.value(0).contains(QStringLiteral("modes=")),
              "a GPU with no outputs is given no modes even when some are set");
    }
    {
        DomainXmlInputs steady = install;
        steady.install_display = false;
        steady.display_refresh_millihz = 359980;
        const QStringList steady_gpus =
            args_after(qemu_args(parse(DomainXmlBuilder::build(vm, steady), "")),
                       QStringLiteral("-device"), QStringLiteral("virtio-gpu-av-pci,"));
        check(steady_gpus.value(0).contains(QStringLiteral(",refresh=359980")),
              "the device is given the refresh in millihertz");
        steady.display_refresh_millihz = 0;
        const QStringList plain_gpus =
            args_after(qemu_args(parse(DomainXmlBuilder::build(vm, steady), "")),
                       QStringLiteral("-device"), QStringLiteral("virtio-gpu-av-pci,"));
        check(!plain_gpus.value(0).contains(QStringLiteral("refresh=")), "none known, none given");
    }
    check(!qemu_args(install_doc).contains(QStringLiteral("-L")),
          "a build tree's QEMU, with no data directory, gets no -L");
    check(!install_doc.elementsByTagName(QStringLiteral("memoryBacking")).isEmpty(),
          "guest RAM is a shared memfd with no shares too");
    check_inbox_devices(install_doc);

    check(!ManagerSettings::needs_restart(ManagerSettings::Key::kDisplayModes) &&
              !ManagerSettings::needs_restart(ManagerSettings::Key::kMatchHostOutput) &&
              !ManagerSettings::needs_restart(ManagerSettings::Key::kDisplayRefresh),
          "the resolution and the refresh apply without a restart");
    check(ManagerSettings::default_value(ManagerSettings::Key::kDisplayRefresh) ==
              QStringLiteral("monitor"),
          "the refresh follows the monitor unless told otherwise");
    check(ManagerSettings::needs_restart(ManagerSettings::Key::kHostGpu) &&
              ManagerSettings::needs_restart(ManagerSettings::Key::kHostWindowMib) &&
              ManagerSettings::needs_restart(ManagerSettings::Key::kRenderGpus),
          "the GPU device's settings need a restart");
    check(ManagerSettings::default_value(ManagerSettings::Key::kHostGpu) ==
                  QStringLiteral("auto") &&
              ManagerSettings::default_value(ManagerSettings::Key::kRenderGpus)
                  .toStringList()
                  .isEmpty(),
          "the GPU defaults are auto and no render GPUs");
    {
        const int window =
            ManagerSettings::default_value(ManagerSettings::Key::kHostWindowMib).toInt();
        const auto host_mib = lsw::host::platform::HostMemory::total_mib();
        const qint64 half = host_mib ? (*host_mib + 1023) / 1024 * 1024 / 2 : 8192;
        check((window == 2048 || window == 4096 || window == 8192) &&
                  (window <= half || window == 2048),
              "the default host window is at most 8 GiB and half the host's memory");
    }

    const QVector<HostShare> shares = {
        HostShare{QStringLiteral("/home/me/a b"), QStringLiteral("Z:"), false},
        HostShare{QStringLiteral("/srv/ro"), QStringLiteral("Y:"), true},
    };
    const QString blob = ManagerSettings::encode_host_shares(shares);
    check(ManagerSettings::decode_host_shares(blob) == shares, "host shares round-trip");
    check(ManagerSettings::encode_host_shares({}).isEmpty(), "no shares encode as empty");
    check(ManagerSettings::decode_host_shares(QString{}).isEmpty(), "empty decodes as no shares");

    check_network();
    check_disk_cache();
    check_boot_display();

    std::printf("%s\n", g_failures == 0 ? "PASS" : "FAIL");
    return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
