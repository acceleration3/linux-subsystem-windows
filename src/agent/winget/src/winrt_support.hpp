#pragma once

// clang-format off
#include <windows.h>
#include <winstring.h>
// clang-format on

#include "lsw/winget/abi.hpp"

#include <wrl/client.h>

#include <stdexcept>
#include <string>
#include <string_view>

namespace lsw::winget {
template<class T>
using ComPtr = Microsoft::WRL::ComPtr<T>;

// A failed call into the COM API, with the stage the JSON error line names.
class ComError : public std::runtime_error {
public:
    ComError(HRESULT hr, std::string stage, const std::string& what);

    [[nodiscard]] HRESULT code() const noexcept { return code_; }
    [[nodiscard]] const std::string& stage() const noexcept { return stage_; }

private:
    HRESULT code_;
    std::string stage_;
};

void check(HRESULT hr, const char* stage, const char* what);

// An owned HSTRING.
class HString {
public:
    HString() noexcept = default;
    explicit HString(std::wstring_view text);
    explicit HString(const std::string& utf8);
    ~HString();
    HString(const HString&) = delete;
    HString& operator=(const HString&) = delete;
    HString(HString&& other) noexcept;
    HString& operator=(HString&& other) noexcept;

    [[nodiscard]] HSTRING get() const noexcept { return value_; }
    [[nodiscard]] HSTRING* put() noexcept;
    [[nodiscard]] std::string utf8() const;

    [[nodiscard]] static std::string to_utf8(std::wstring_view wide);
    [[nodiscard]] static std::wstring to_wide(std::string_view utf8);

private:
    HSTRING value_ = nullptr;
};

template<class I, class From>
[[nodiscard]] ComPtr<I> try_query(From* from) {
    ComPtr<I> out;
    if (from != nullptr) {
        static_cast<IUnknown*>(from)->QueryInterface(abi::iid_of<I>, reinterpret_cast<void**>(out.GetAddressOf()));
    }
    return out;
}

// Reads a string property; an empty string when the getter fails or the server is too old for it.
template<class I, class Getter>
[[nodiscard]] std::string read_string(I* object, Getter getter) {
    HString value;
    if (object == nullptr || FAILED((object->*getter)(value.put()))) {
        return {};
    }
    return value.utf8();
}

}
