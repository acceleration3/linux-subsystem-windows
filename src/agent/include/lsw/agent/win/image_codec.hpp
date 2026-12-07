#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace lsw::agent::win {
class ImageCodec {
public:
    enum class Format { Png, Jpeg };

    struct Encoding {
        Format format = Format::Png;
        int quality = 90;
        int width = 0;
        int height = 0;

        [[nodiscard]] bool operator==(const Encoding&) const noexcept = default;
    };

    ImageCodec() = delete;

    static constexpr std::size_t kMaxDibBytes = 64U * 1024U * 1024U;

    // Opaque 32-bit BGRA pixels, top row first, scaled to the encoding's size; empty on failure.
    [[nodiscard]] static std::vector<std::uint8_t> encode(const std::uint8_t* bgra, int width,
                                                          int height, const Encoding& encoding);

    [[nodiscard]] static std::vector<std::uint8_t> dib_to_png(const std::uint8_t* dib,
                                                              std::size_t size);
    [[nodiscard]] static std::vector<std::uint8_t> png_to_dib(const std::vector<std::uint8_t>& png);
};

}
