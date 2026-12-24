#pragma once
#include <windows.h>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>

namespace remote {

// CLIPRDR acknowledges format lists in order, without a sequence number.
// Ignore late replies for older copies. Retry a rejected current offer once.
struct ClipboardOffers {
    unsigned pending = 0;
    DWORD sequence = 0;
    bool retried = false;
    ULONGLONG deadline = 0;
    void Sent(DWORD copy, ULONGLONG now) {
        if (sequence != copy) retried = false;
        sequence = copy;
        ++pending;
        deadline = now + 500;
    }
    bool Reply(bool ok, DWORD current) {
        if (!pending || --pending || ok || !sequence || sequence != current || retried) return false;
        retried = true;
        return true;
    }
    bool Waiting(ULONGLONG now) const { return pending && sequence && now < deadline; }
};

inline bool OpenClipboardWithRetry(HWND owner = nullptr, int maxAttempts = 8) {
    // Runs on the session worker thread: 8 x 6 ms (~42 ms worst) absorbs brief Explorer/OLE
    // clipboard contention without the old 12 x 8 ms (~88 ms) stall.
    for (int attempt = 0; attempt < maxAttempts; ++attempt) {
        if (OpenClipboard(owner)) return true;
        if (attempt + 1 < maxAttempts) Sleep(6);
    }
    return false;
}

inline std::string WideToAnsiText(const std::string& wide) {
    if (wide.empty()) return {};
    const int wideChars = static_cast<int>(wide.size() / sizeof(wchar_t));
    if (wideChars <= 0) return {};
    const auto* text = reinterpret_cast<const wchar_t*>(wide.data());
    const int length = WideCharToMultiByte(CP_ACP, 0, text, wideChars, nullptr, 0, nullptr, nullptr);
    if (length <= 0) return {};
    std::string result(static_cast<std::size_t>(length), '\0');
    WideCharToMultiByte(CP_ACP, 0, text, wideChars, result.data(), length, nullptr, nullptr);
    return result;
}

inline std::string AnsiToWideText(const std::string& ansi) {
    if (ansi.empty()) return {};
    const int ansiChars = static_cast<int>(ansi.size());
    const int length = MultiByteToWideChar(CP_ACP, 0, ansi.data(), ansiChars, nullptr, 0);
    if (length <= 0) return {};
    std::string result(static_cast<std::size_t>(length) * sizeof(wchar_t), '\0');
    MultiByteToWideChar(CP_ACP, 0, ansi.data(), ansiChars, reinterpret_cast<wchar_t*>(result.data()), length);
    return result;
}

// 读取本地剪贴板文本；缺少请求的格式时在 CF_UNICODETEXT / CF_TEXT 之间转换。
inline std::string ReadLocalClipboardText(UINT format) {
    std::string result;
    if (!OpenClipboardWithRetry()) return result;
    if (IsClipboardFormatAvailable(format)) {
        HANDLE handle = GetClipboardData(format);
        if (handle) {
            const SIZE_T size = GlobalSize(handle);
            const void* data = GlobalLock(handle);
            if (data && size > 0) {
                if (format == CF_UNICODETEXT) {
                    const auto* chars = static_cast<const wchar_t*>(data);
                    const SIZE_T count = wcsnlen(chars, size / sizeof(wchar_t));
                    result.assign(static_cast<const char*>(data), count * sizeof(wchar_t));
                    result.append(sizeof(wchar_t), '\0');
                } else {
                    const auto* chars = static_cast<const char*>(data);
                    const SIZE_T count = strnlen(chars, size);
                    result.assign(chars, count);
                    result.push_back('\0');
                }
            }
            if (data) GlobalUnlock(handle);
        }
    }
    CloseClipboard();
    return result;
}

inline std::string ClipboardTextFromLocal(UINT format) {
    std::string data = ReadLocalClipboardText(format);
    if (!data.empty()) return data;
    if (format == CF_TEXT) return WideToAnsiText(ReadLocalClipboardText(CF_UNICODETEXT));
    if (format == CF_UNICODETEXT) return AnsiToWideText(ReadLocalClipboardText(CF_TEXT));
    return data;
}

inline bool SetClipboardAlloc(UINT format, const std::string& payload) {
    HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, payload.size());
    if (!memory) return false;
    void* destination = GlobalLock(memory);
    if (destination) {
        std::memcpy(destination, payload.data(), payload.size());
        GlobalUnlock(memory);
        if (SetClipboardData(format, memory)) return true;
    }
    GlobalFree(memory);
    return false;
}

constexpr size_t kMaxClipboardBitmap = 128u * 1024 * 1024;

inline bool ClipboardBitmap(UINT format) {
    return format == CF_DIB || format == CF_DIBV5;
}

// A clipboard DIB starts at the info header, without a BITMAPFILEHEADER.
// Compute the packed length instead of forwarding GlobalAlloc padding.
inline size_t ClipboardBitmapSize(UINT format, const void* data, size_t length) {
    BITMAPINFOHEADER header{};
    if (!data || length < sizeof(header) || !ClipboardBitmap(format)) return 0;
    std::memcpy(&header, data, sizeof(header));
    const auto bytes = header.biSize;
    if (bytes > length || (bytes != sizeof(header) && bytes != sizeof(BITMAPV4HEADER) &&
        bytes != sizeof(BITMAPV5HEADER)) || (format == CF_DIBV5 && bytes != sizeof(BITMAPV5HEADER))) return 0;
    if (header.biPlanes != 1 || header.biWidth <= 0 || header.biWidth > 32767 ||
        !header.biHeight || header.biHeight < -32767 || header.biHeight > 32767) return 0;
    const auto bits = header.biBitCount;
    if (bits != 1 && bits != 4 && bits != 8 && bits != 16 && bits != 24 && bits != 32) return 0;
    const bool masks = header.biCompression == BI_BITFIELDS;
    if ((masks && bits != 16 && bits != 32) || (!masks && header.biCompression != BI_RGB)) return 0;
    if (bytes == sizeof(BITMAPV5HEADER)) {
        BITMAPV5HEADER v5{};
        std::memcpy(&v5, data, sizeof(v5));
        // MinGW defines PROFILE_LINKED and PROFILE_EMBEDDED as multi-character literals.
        constexpr DWORD linked = 0x4c494e4b, embedded = 0x4d424544;
        if (v5.bV5ProfileData || v5.bV5ProfileSize || v5.bV5CSType == linked ||
            v5.bV5CSType == embedded) return 0;
    }
    const DWORD palette = bits <= 8 ? (1u << bits) : 0;
    if (header.biClrUsed > (palette ? palette : 256)) return 0;
    const uint64_t colors = header.biClrUsed ? header.biClrUsed : palette;
    const uint64_t stride = ((uint64_t(header.biWidth) * bits + 31) / 32) * 4;
    const uint64_t pixels = stride * std::abs(header.biHeight);
    if (header.biSizeImage && header.biSizeImage != pixels) return 0;
    const uint64_t size = bytes + (masks && bytes == sizeof(header) ? 12 : 0) + colors * 4 + pixels;
    return size <= length && size <= kMaxClipboardBitmap ? static_cast<size_t>(size) : 0;
}

inline std::string ReadLocalClipboardBitmap(UINT format, DWORD expected, DWORD* rendered = nullptr) {
    std::string result;
    if (!OpenClipboardWithRetry()) return result;
    if (GetClipboardSequenceNumber() == expected) {
        if (HANDLE block = GetClipboardData(format)) {
            if (const auto* data = static_cast<const char*>(GlobalLock(block))) {
                const auto size = ClipboardBitmapSize(format, data, GlobalSize(block));
                if (size) {
                    result.assign(data, size);
                    // Synthesized DIB/DIBV5 can change the sequence during GetClipboardData.
                    if (rendered) *rendered = GetClipboardSequenceNumber();
                }
                GlobalUnlock(block);
            }
        }
    }
    CloseClipboard();
    return result;
}

inline bool WriteLocalClipboard(UINT format, std::string payload, DWORD expected, DWORD* written = nullptr) {
    if (payload.empty()) return false;
    if (ClipboardBitmap(format)) {
        const auto size = ClipboardBitmapSize(format, payload.data(), payload.size());
        if (!size) return false;
        payload.resize(size);
    } else if (format == CF_UNICODETEXT) {
        if ((payload.size() & 1u) != 0) payload.push_back('\0');
        if (payload.size() < 2 || payload[payload.size() - 2] != '\0' || payload[payload.size() - 1] != '\0') {
            payload.push_back('\0');
            payload.push_back('\0');
        }
    } else if (format != CF_TEXT) return false;
    else if (payload.back() != '\0') {
        payload.push_back('\0');
    }
    // EmptyClipboard must assign a real owner. All data is rendered immediately.
    HWND owner = CreateWindowExW(0, L"STATIC", nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    if (!owner) return false;
    if (!OpenClipboardWithRetry(owner)) {
        DestroyWindow(owner);
        return false;
    }
    bool ok = false;
    if (GetClipboardSequenceNumber() == expected && EmptyClipboard()) {
        ok = SetClipboardAlloc(format, payload);
        // 同时提供另一种文本格式，兼容只读取 ANSI / 只读取 Unicode 的本地应用。
        if (format == CF_UNICODETEXT) {
            const std::string ansi = WideToAnsiText(payload);
            if (!ansi.empty()) SetClipboardAlloc(CF_TEXT, ansi);
        } else if (format == CF_TEXT) {
            std::string wide = AnsiToWideText(payload);
            if (!wide.empty()) {
                if (wide.size() < 2 || wide[wide.size() - 2] != '\0' || wide[wide.size() - 1] != '\0') {
                    wide.push_back('\0');
                    wide.push_back('\0');
                }
                SetClipboardAlloc(CF_UNICODETEXT, wide);
            }
        }
    }
    CloseClipboard();
    // Windows publishes synthesized bitmap formats on CloseClipboard. Only
    // adopt that final sequence while this write still owns the clipboard.
    const bool stillOurs = ok && GetClipboardOwner() == owner;
    // Destroy the temporary owner BEFORE sampling the final sequence: destroying
    // it (or viewer notifications around it) can advance the sequence once more.
    // Missing that bump makes the next poll re-send our own clipboard to the server.
    DestroyWindow(owner);
    if (stillOurs && written) *written = GetClipboardSequenceNumber();
    return ok;
}

} // namespace remote
