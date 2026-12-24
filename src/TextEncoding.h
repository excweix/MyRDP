#pragma once

#include <windows.h>
#include <climits>
#include <string>
#include <vector>

namespace remote {

using Bytes = std::vector<char>;

// UTF-8 与 UTF-16 互转，供界面、会话和运行库加载共用。
inline Bytes WideToUtf8(const std::wstring& text) {
    Bytes out;
    if (text.empty()) return out;
    const int size = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0,
                                         nullptr, nullptr);
    if (size <= 0) return out;
    out.resize(static_cast<size_t>(size));
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), out.data(), size, nullptr,
                        nullptr);
    return out;
}

inline std::string NarrowUtf8(const std::wstring& text) {
    if (text.empty() || text.size() > static_cast<std::size_t>(INT_MAX)) return {};
    const int inputLength = static_cast<int>(text.size());
    const int length = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), inputLength,
                                           nullptr, 0, nullptr, nullptr);
    if (length <= 0) return {};
    std::string result(static_cast<std::size_t>(length), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), inputLength, result.data(), length,
                            nullptr, nullptr) != length) {
        return {};
    }
    return result;
}

inline std::wstring Utf8ToWide(const char* data, size_t length) {
    if (!data || length == 0 || length > static_cast<size_t>(INT_MAX)) return {};
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data, static_cast<int>(length), nullptr, 0);
    if (size <= 0) return {};
    std::wstring out(static_cast<size_t>(size), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data, static_cast<int>(length), out.data(), size) <= 0) {
        return {};
    }
    return out;
}

inline std::wstring Utf8ToWide(const Bytes& bytes) {
    return Utf8ToWide(bytes.data(), bytes.size());
}

// 以 NUL 结尾的 UTF-8 字符串（FreeRDP 返回的 C 字符串）。
inline std::wstring WidenCString(const char* value) {
    if (!value || !*value) return {};
    const int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value, -1, nullptr, 0);
    if (length <= 1) return {};
    std::wstring result(static_cast<std::size_t>(length), L'\0');
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value, -1, result.data(), length)) return {};
    result.pop_back();
    return result;
}

} // namespace remote
