#include "lsw/host/services/winget/mszip.hpp"

#include <cstdint>
#include <zlib.h>

namespace lsw::host::services::winget {

namespace {

constexpr qsizetype kHeader = 24;
constexpr qsizetype kWindow = 32768;
// No versionData or manifest comes near this; it bounds what a corrupt header can ask for.
constexpr std::uint64_t kMaxSize = 64ULL * 1024 * 1024;

std::uint64_t read_le(const QByteArray& bytes, qsizetype at, int width) {
    std::uint64_t value = 0;
    for (int i = width - 1; i >= 0; --i) {
        value = (value << 8) | static_cast<std::uint8_t>(bytes[at + i]);
    }
    return value;
}

bool inflate_block(const char* data, qsizetype size, const QByteArray& dictionary,
                   std::uint64_t expect, QByteArray& out) {
    z_stream stream{};
    if (inflateInit2(&stream, -MAX_WBITS) != Z_OK) {
        return false;
    }
    if (!dictionary.isEmpty()) {
        const qsizetype take = std::min(dictionary.size(), kWindow);
        const auto* tail =
            reinterpret_cast<const Bytef*>(dictionary.constData() + dictionary.size() - take);
        if (inflateSetDictionary(&stream, tail, static_cast<uInt>(take)) != Z_OK) {
            inflateEnd(&stream);
            return false;
        }
    }
    const qsizetype before = out.size();
    out.resize(before + static_cast<qsizetype>(expect));
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(data));
    stream.avail_in = static_cast<uInt>(size);
    stream.next_out = reinterpret_cast<Bytef*>(out.data() + before);
    stream.avail_out = static_cast<uInt>(expect);
    const int rc = inflate(&stream, Z_FINISH);
    const bool whole = rc == Z_STREAM_END && stream.total_out == expect;
    inflateEnd(&stream);
    return whole;
}

}  // namespace

std::optional<QByteArray> mszip_decode(const QByteArray& packed) {
    if (packed.size() < kHeader || read_le(packed, 0, 4) != 0xC0E5510AULL) {
        return std::nullopt;
    }
    const std::uint64_t total = read_le(packed, 8, 8);
    const std::uint64_t block = read_le(packed, 16, 8);
    if (total > kMaxSize || (total > 0 && block == 0)) {
        return std::nullopt;
    }
    QByteArray out;
    out.reserve(static_cast<qsizetype>(total));
    qsizetype at = kHeader;
    while (static_cast<std::uint64_t>(out.size()) < total) {
        if (at + 6 > packed.size()) {
            return std::nullopt;
        }
        const auto size = static_cast<qsizetype>(read_le(packed, at, 4));
        at += 4;
        if (size < 2 || at + size > packed.size() || packed[at] != 'C' || packed[at + 1] != 'K') {
            return std::nullopt;
        }
        const std::uint64_t expect =
            std::min<std::uint64_t>(block, total - static_cast<std::uint64_t>(out.size()));
        const QByteArray dictionary = out.right(kWindow);
        if (!inflate_block(packed.constData() + at + 2, size - 2, dictionary, expect, out)) {
            return std::nullopt;
        }
        at += size;
    }
    return out;
}

}  // namespace lsw::host::services::winget
