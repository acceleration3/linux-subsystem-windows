#include "lsw/agent/win/screen_capture.hpp"

#include "lsw/agent/win/error_text.hpp"

// clang-format off
#include <windows.h>
// clang-format on

#include <stdexcept>
#include <string>

namespace lsw::agent::win {

namespace {
constexpr UINT kRenderFullContent = 0x00000002;

HBITMAP top_down_bitmap(HDC dc, int width, int height, void** bits) {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    return ::CreateDIBSection(dc, &info, DIB_RGB_COLORS, bits, nullptr, 0);
}

}  // namespace

ScreenCapture::ScreenCapture(const PixelRect& area) : area_(area) {
    HDC screen = ::GetDC(nullptr);
    dc_ = ::CreateCompatibleDC(screen);
    ::ReleaseDC(nullptr, screen);
    void* bits = nullptr;
    if (dc_ != nullptr) {
        bitmap_ = top_down_bitmap(static_cast<HDC>(dc_), area.width, area.height, &bits);
    }
    if (bitmap_ == nullptr) {
        const std::string why = ErrorText::last_error();
        if (dc_ != nullptr) {
            ::DeleteDC(static_cast<HDC>(dc_));
        }
        throw std::runtime_error("no bitmap for " + std::to_string(area.width) + "x" +
                                 std::to_string(area.height) + " pixels: " + why);
    }
    bits_ = static_cast<std::uint8_t*>(bits);
    previous_ = ::SelectObject(static_cast<HDC>(dc_), static_cast<HBITMAP>(bitmap_));
}

ScreenCapture::~ScreenCapture() {
    ::SelectObject(static_cast<HDC>(dc_), static_cast<HGDIOBJ>(previous_));
    ::DeleteObject(static_cast<HBITMAP>(bitmap_));
    ::DeleteDC(static_cast<HDC>(dc_));
}

void ScreenCapture::copy_screen() {
    HDC screen = ::GetDC(nullptr);
    const BOOL copied = ::BitBlt(static_cast<HDC>(dc_), 0, 0, area_.width, area_.height, screen,
                                 area_.x, area_.y, SRCCOPY | CAPTUREBLT);
    const std::string why = copied == FALSE ? ErrorText::last_error() : std::string{};
    ::ReleaseDC(nullptr, screen);
    if (copied == FALSE) {
        throw std::runtime_error("the screen could not be copied: " + why);
    }
}

void ScreenCapture::print_window(std::uintptr_t hwnd_raw) {
    auto* hwnd = reinterpret_cast<HWND>(hwnd_raw);
    RECT outer{};
    if (::GetWindowRect(hwnd, &outer) == FALSE) {
        throw std::runtime_error("there is no window " + std::to_string(hwnd_raw));
    }
    // PrintWindow waits for the window to paint.
    if (::IsHungAppWindow(hwnd) != FALSE) {
        throw std::runtime_error("window " + std::to_string(hwnd_raw) + " is not responding");
    }
    HDC window_dc = ::CreateCompatibleDC(static_cast<HDC>(dc_));
    void* bits = nullptr;
    HBITMAP whole =
        top_down_bitmap(window_dc, outer.right - outer.left, outer.bottom - outer.top, &bits);
    if (window_dc == nullptr || whole == nullptr) {
        const std::string why = ErrorText::last_error();
        ::DeleteObject(whole);
        ::DeleteDC(window_dc);
        throw std::runtime_error("no bitmap for window " + std::to_string(hwnd_raw) + ": " + why);
    }
    HGDIOBJ previous = ::SelectObject(window_dc, whole);
    const BOOL printed = ::PrintWindow(hwnd, window_dc, kRenderFullContent);
    if (printed != FALSE) {
        ::BitBlt(static_cast<HDC>(dc_), 0, 0, area_.width, area_.height, window_dc,
                 area_.x - outer.left, area_.y - outer.top, SRCCOPY);
    }
    ::SelectObject(window_dc, previous);
    ::DeleteObject(whole);
    ::DeleteDC(window_dc);
    if (printed == FALSE) {
        throw std::runtime_error("window " + std::to_string(hwnd_raw) + " did not draw itself");
    }
}

void ScreenCapture::draw_pointer() {
    CURSORINFO cursor{};
    cursor.cbSize = sizeof(cursor);
    if (::GetCursorInfo(&cursor) == FALSE || (cursor.flags & CURSOR_SHOWING) == 0 ||
        cursor.hCursor == nullptr) {
        return;
    }
    ICONINFO icon{};
    if (::GetIconInfo(cursor.hCursor, &icon) == FALSE) {
        return;
    }
    ::DrawIconEx(static_cast<HDC>(dc_),
                 cursor.ptScreenPos.x - static_cast<int>(icon.xHotspot) - area_.x,
                 cursor.ptScreenPos.y - static_cast<int>(icon.yHotspot) - area_.y, cursor.hCursor,
                 0, 0, 0, nullptr, DI_NORMAL);
    if (icon.hbmMask != nullptr) {
        ::DeleteObject(icon.hbmMask);
    }
    if (icon.hbmColor != nullptr) {
        ::DeleteObject(icon.hbmColor);
    }
}

const std::uint8_t* ScreenCapture::pixels() {
    ::GdiFlush();
    const std::size_t count =
        static_cast<std::size_t>(area_.width) * static_cast<std::size_t>(area_.height);
    for (std::size_t i = 0; i < count; ++i) {
        bits_[i * 4 + 3] = 0xFF;
    }
    return bits_;
}

}  // namespace lsw::agent::win
