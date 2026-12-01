#include "lsw/agent/pkg/byte_rate.hpp"

namespace lsw::agent::pkg {

void ByteRate::sample(std::uint64_t at_ms, std::uint64_t bytes) {
    if (!last_ms_ || bytes < last_bytes_ || at_ms < *last_ms_) {
        last_ms_ = at_ms;
        last_bytes_ = bytes;
        return;
    }
    const std::uint64_t span = at_ms - *last_ms_;
    if (span < kLeastSpanMs) {
        return;
    }
    const std::uint64_t now = (bytes - last_bytes_) * 1000U / span;
    rate_ = rate_ ? (*rate_ + now) / 2U : now;
    last_ms_ = at_ms;
    last_bytes_ = bytes;
}

}
