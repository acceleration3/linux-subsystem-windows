#include "lsw/host/platform/zip_extractor.hpp"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <zlib.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>

namespace lsw::host::platform {

namespace {

constexpr std::uint32_t kEndSignature = 0x06054b50;
constexpr std::uint32_t kCentralSignature = 0x02014b50;
constexpr std::uint32_t kLocalSignature = 0x04034b50;
constexpr std::uint32_t kEnd64Signature = 0x06064b50;
constexpr std::uint32_t kEnd64LocatorSignature = 0x07064b50;
constexpr qsizetype kEnd64LocatorSize = 20;
constexpr qsizetype kEnd64Size = 56;
constexpr std::uint16_t kZip64Extra = 0x0001;
constexpr std::uint32_t kZip64Mark = 0xffffffff;
constexpr qsizetype kEndSize = 22;
constexpr qsizetype kCentralSize = 46;
constexpr qsizetype kLocalSize = 30;
constexpr qsizetype kMaxComment = 65535;
constexpr std::uint16_t kStored = 0;
constexpr std::uint16_t kDeflated = 8;

std::uint32_t u16(const QByteArray& bytes, qsizetype at) {
    const auto* p = reinterpret_cast<const std::uint8_t*>(bytes.constData()) + at;
    return static_cast<std::uint32_t>(p[0] | (p[1] << 8));
}

std::uint32_t u32(const QByteArray& bytes, qsizetype at) {
    return u16(bytes, at) | (u16(bytes, at + 2) << 16);
}

std::uint64_t u64(const QByteArray& bytes, qsizetype at) {
    return u32(bytes, at) | (static_cast<std::uint64_t>(u32(bytes, at + 4)) << 32);
}

// A Zip64 entry keeps the 32-bit fields at 0xffffffff and the real values, in this order and
// only for those, in its 0x0001 extra field.
void zip64_fields(const QByteArray& zip, qsizetype extra, qsizetype extra_len, std::uint64_t& size,
                  std::uint64_t& packed_size, std::uint64_t& local) {
    for (qsizetype at = extra; at + 4 <= extra + extra_len;) {
        const auto id = u16(zip, at);
        const qsizetype length = u16(zip, at + 2);
        if (id == kZip64Extra) {
            qsizetype field = at + 4;
            const qsizetype stop = std::min(at + 4 + length, extra + extra_len);
            for (std::uint64_t* value : {&size, &packed_size, &local}) {
                if (*value == kZip64Mark && field + 8 <= stop) {
                    *value = u64(zip, field);
                    field += 8;
                }
            }
            return;
        }
        at += 4 + length;
    }
}

bool inflate_raw(const QByteArray& packed, QByteArray& out, std::uint32_t size) {
    out.resize(static_cast<qsizetype>(size));
    z_stream stream{};
    if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) {
        return false;
    }
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(packed.constData()));
    stream.avail_in = static_cast<uInt>(packed.size());
    stream.next_out = reinterpret_cast<Bytef*>(out.data());
    stream.avail_out = static_cast<uInt>(out.size());
    const int rc = inflate(&stream, Z_FINISH);
    const bool whole = rc == Z_STREAM_END && stream.total_out == size;
    inflateEnd(&stream);
    return whole || (size == 0 && rc == Z_STREAM_END);
}

QString safe_name(QString name) {
    name.replace(QLatin1Char('\\'), QLatin1Char('/'));
    if (name.startsWith(QLatin1Char('/'))) {
        return {};
    }
    for (const QString& part : name.split(QLatin1Char('/'))) {
        if (part == QLatin1String("..")) {
            return {};
        }
    }
    return name;
}

}

bool ZipExtractor::extract(const QString& zip_path, const QString& out_dir, QString& error) {
    QFile file{zip_path};
    if (!file.open(QIODevice::ReadOnly)) {
        error = QStringLiteral("cannot read %1: %2").arg(zip_path, file.errorString());
        return false;
    }
    const QByteArray zip = file.readAll();
    file.close();

    qsizetype end = -1;
    const qsizetype lowest = qMax<qsizetype>(0, zip.size() - kEndSize - kMaxComment);
    for (qsizetype at = zip.size() - kEndSize; at >= lowest; --at) {
        if (u32(zip, at) == kEndSignature) {
            end = at;
            break;
        }
    }
    if (end < 0) {
        error = QStringLiteral("%1 is not a zip file").arg(zip_path);
        return false;
    }
    std::uint64_t count = u16(zip, end + 10);
    std::uint64_t directory = u32(zip, end + 16);
    // Zip64 (MSIX packages are written so): the real count and offset sit in the Zip64 end
    // record that the locator just before the end record points to.
    const qsizetype locator = end - kEnd64LocatorSize;
    if ((count == 0xffff || directory == kZip64Mark) && locator >= 0 &&
        u32(zip, locator) == kEnd64LocatorSignature) {
        const std::uint64_t end64 = u64(zip, locator + 8);
        if (end64 + kEnd64Size > static_cast<std::uint64_t>(zip.size()) ||
            u32(zip, static_cast<qsizetype>(end64)) != kEnd64Signature) {
            error = QStringLiteral("the zip's Zip64 directory is damaged");
            return false;
        }
        count = u64(zip, static_cast<qsizetype>(end64) + 32);
        directory = u64(zip, static_cast<qsizetype>(end64) + 48);
    }
    if (directory > static_cast<std::uint64_t>(zip.size())) {
        error = QStringLiteral("the zip directory is damaged");
        return false;
    }
    qsizetype at = static_cast<qsizetype>(directory);

    QDir{}.mkpath(out_dir);
    for (std::uint64_t i = 0; i < count; ++i) {
        if (at + kCentralSize > zip.size() || u32(zip, at) != kCentralSignature) {
            error = QStringLiteral("the zip directory is damaged");
            return false;
        }
        const std::uint16_t method = static_cast<std::uint16_t>(u16(zip, at + 10));
        const std::uint32_t crc = u32(zip, at + 16);
        std::uint64_t packed_size = u32(zip, at + 20);
        std::uint64_t size = u32(zip, at + 24);
        const qsizetype name_len = u16(zip, at + 28);
        const qsizetype extra_len = u16(zip, at + 30);
        const qsizetype comment_len = u16(zip, at + 32);
        std::uint64_t local_at = u32(zip, at + 42);
        if (at + kCentralSize + name_len + extra_len > zip.size()) {
            error = QStringLiteral("the zip directory is damaged");
            return false;
        }
        zip64_fields(zip, at + kCentralSize + name_len, extra_len, size, packed_size, local_at);
        if (local_at > static_cast<std::uint64_t>(zip.size()) ||
            size > static_cast<std::uint64_t>(std::numeric_limits<std::uint32_t>::max())) {
            error = QStringLiteral("the zip directory is damaged");
            return false;
        }
        const auto local = static_cast<qsizetype>(local_at);
        const QString name = safe_name(QString::fromUtf8(zip.mid(at + kCentralSize, name_len)));
        at += kCentralSize + name_len + extra_len + comment_len;

        if (name.isEmpty()) {
            error = QStringLiteral("the zip holds a path outside its folder");
            return false;
        }
        if (name.endsWith(QLatin1Char('/'))) {
            QDir{}.mkpath(QDir{out_dir}.filePath(name));
            continue;
        }
        if (local + kLocalSize > zip.size() || u32(zip, local) != kLocalSignature) {
            error = QStringLiteral("%1 has no data in the zip").arg(name);
            return false;
        }
        const qsizetype data = local + kLocalSize + u16(zip, local + 26) + u16(zip, local + 28);
        if (data + static_cast<qsizetype>(packed_size) > zip.size()) {
            error = QStringLiteral("%1 is cut short in the zip").arg(name);
            return false;
        }
        const QByteArray packed = zip.mid(data, static_cast<qsizetype>(packed_size));
        QByteArray content;
        if (method == kStored) {
            content = packed;
        } else if (method != kDeflated ||
                   !inflate_raw(packed, content, static_cast<std::uint32_t>(size))) {
            error = QStringLiteral("%1 cannot be unpacked").arg(name);
            return false;
        }
        const auto sum = static_cast<std::uint32_t>(
            crc32(0, reinterpret_cast<const Bytef*>(content.constData()), static_cast<uInt>(content.size())));
        if (sum != crc) {
            error = QStringLiteral("%1 is damaged in the zip").arg(name);
            return false;
        }

        const QString target = QDir{out_dir}.filePath(name);
        QDir{}.mkpath(QFileInfo{target}.absolutePath());
        QFile out{target};
        if (!out.open(QIODevice::WriteOnly | QIODevice::Truncate) || out.write(content) != content.size()) {
            error = QStringLiteral("cannot write %1: %2").arg(target, out.errorString());
            return false;
        }
    }
    return true;
}

}
