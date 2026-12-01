#pragma once

#include <cstdint>
#include <optional>

namespace lsw::agent::pkg {
// A download's speed from its byte counts: samples closer than kLeastSpanMs to the last one used
// wait, and each new speed is averaged with the one before so a burst does not swing it.
class ByteRate {
public:
    static constexpr std::uint64_t kLeastSpanMs = 500;

    void sample(std::uint64_t at_ms, std::uint64_t bytes);

    [[nodiscard]] std::optional<std::uint64_t> per_second() const noexcept { return rate_; }

private:
    std::optional<std::uint64_t> last_ms_;
    std::uint64_t last_bytes_ = 0;
    std::optional<std::uint64_t> rate_;
};

}
