#pragma once

#include "lsw/agent/win/pixel_rect.hpp"

#include <cstdint>
#include <vector>

namespace lsw::agent::win {
// An area of the desktop, captured into 32-bit BGRA pixels, top row first.
class ScreenCapture {
public:
    // Throws std::runtime_error when Windows has no memory for the area.
    explicit ScreenCapture(const PixelRect& area);
    ~ScreenCapture();

    ScreenCapture(const ScreenCapture&) = delete;
    ScreenCapture& operator=(const ScreenCapture&) = delete;

    // The composed screen, as the user sees it, windows on top of each other included.
    void copy_screen();

    // What the window draws, also where other windows cover it (PrintWindow with
    // PW_RENDERFULLCONTENT).
    void print_window(std::uintptr_t hwnd);

    void draw_pointer();

    [[nodiscard]] const PixelRect& area() const noexcept { return area_; }

    // Opaque: the alpha that GDI leaves undefined is set.
    [[nodiscard]] const std::uint8_t* pixels();

private:
    PixelRect area_;
    void* dc_ = nullptr;
    void* bitmap_ = nullptr;
    void* previous_ = nullptr;
    std::uint8_t* bits_ = nullptr;
};

}  // namespace lsw::agent::win
