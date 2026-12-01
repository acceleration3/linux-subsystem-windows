#pragma once

#include <QByteArray>
#include <optional>

namespace lsw::host::services::winget {

// winget's .mszyml files: the Windows Compression API's MSZIP buffer format. A 24-byte header
// (magic 0A 51 E5 C0, the algorithm, the whole size and the block size, both 64-bit), then per
// block its packed size (32-bit) and "CK" followed by raw deflate whose dictionary is the
// previous block's output. Empty when the data is not that or does not inflate to its size.
[[nodiscard]] std::optional<QByteArray> mszip_decode(const QByteArray& packed);

}  // namespace lsw::host::services::winget
