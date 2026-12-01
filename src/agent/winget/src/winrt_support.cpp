#include "winrt_support.hpp"

namespace lsw::winget {

namespace {

std::string system_text(HRESULT hr) {
    wchar_t* buffer = nullptr;
    const DWORD n = ::FormatMessageW(FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
                                         FORMAT_MESSAGE_IGNORE_INSERTS,
                                     nullptr, static_cast<DWORD>(hr), 0, reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    if (n == 0 || buffer == nullptr) {
        return {};
    }
    std::wstring text{buffer, n};
    ::LocalFree(buffer);
    while (!text.empty() && (text.back() == L'\n' || text.back() == L'\r' || text.back() == L' ')) {
        text.pop_back();
    }
    return HString::to_utf8(text);
}

}

ComError::ComError(HRESULT hr, std::string stage, const std::string& what)
    : std::runtime_error([&] {
          const auto text = FAILED(hr) ? system_text(hr) : std::string{};
          return text.empty() ? what : what + ": " + text;
      }()),
      code_{hr},
      stage_{std::move(stage)} {}

void check(HRESULT hr, const char* stage, const char* what) {
    if (FAILED(hr)) {
        throw ComError{hr, stage, what};
    }
}

HString::HString(std::wstring_view text) {
    check(::WindowsCreateString(text.data(), static_cast<UINT32>(text.size()), &value_), "string",
          "WindowsCreateString");
}

HString::HString(const std::string& utf8) : HString{std::wstring_view{to_wide(utf8)}} {}

HString::~HString() {
    if (value_ != nullptr) {
        ::WindowsDeleteString(value_);
    }
}

HString::HString(HString&& other) noexcept : value_{other.value_} {
    other.value_ = nullptr;
}

HString& HString::operator=(HString&& other) noexcept {
    if (this != &other) {
        if (value_ != nullptr) {
            ::WindowsDeleteString(value_);
        }
        value_ = other.value_;
        other.value_ = nullptr;
    }
    return *this;
}

HSTRING* HString::put() noexcept {
    if (value_ != nullptr) {
        ::WindowsDeleteString(value_);
        value_ = nullptr;
    }
    return &value_;
}

std::string HString::utf8() const {
    UINT32 length = 0;
    const wchar_t* raw = ::WindowsGetStringRawBuffer(value_, &length);
    return to_utf8(std::wstring_view{raw, length});
}

std::string HString::to_utf8(std::wstring_view wide) {
    if (wide.empty()) {
        return {};
    }
    const int n = ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr,
                                        nullptr);
    std::string out(static_cast<std::size_t>(n), '\0');
    ::WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring HString::to_wide(std::string_view utf8) {
    if (utf8.empty()) {
        return {};
    }
    const int n = ::MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    std::wstring out(static_cast<std::size_t>(n), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), n);
    return out;
}

}
