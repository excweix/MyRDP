#pragma once
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

namespace remote {

// MS-RDPECLIP packed file list uses the Windows FILEDESCRIPTORW layout.
static_assert(sizeof(FILEDESCRIPTORW) == 592);
constexpr size_t kMaxClipboardFiles = 16384;
constexpr DWORD kMaxClipboardRead = 16 * 1024 * 1024;
// 这两个回调跑在连接线程上：不结时限就会让画面、输入和剪贴板一起停住，直到被判为断线。
constexpr ULONGLONG kDescribeBudgetMs = 3000;
constexpr DWORD kClipboardReadTimeoutMs = 8000;

inline bool SafeClipboardName(const wchar_t* name) {
    const size_t length = wcsnlen(name, MAX_PATH);
    if (!length || length == MAX_PATH || wcspbrk(name, L":/<>\"|?*")) return false;
    for (const wchar_t* part = name; ; ) {
        const auto end = wcschr(part, L'\\');
        const auto n = end ? size_t(end - part) : wcslen(part);
        if (!n || part[n-1] == L'.' || part[n-1] == L' ') return false;
        if (!end) return true;
        part = end + 1;
    }
}

inline bool ValidClipboardList(const void* data, size_t size) {
    if (!data || size < sizeof(DWORD)) return false;
    DWORD count;
    std::memcpy(&count, data, sizeof(count));
    if (!count || count > kMaxClipboardFiles || size != 4 + count * sizeof(FILEDESCRIPTORW)) return false;
    for (DWORD i = 0; i < count; ++i) {
        FILEDESCRIPTORW file{};
        std::memcpy(&file, static_cast<const BYTE*>(data) + 4 + i * sizeof(file), sizeof(file));
        if (!SafeClipboardName(file.cFileName) || (file.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
            return false;
    }
    return true;
}

class ClipboardFiles {
    struct Entry {
        std::wstring path;
        FILETIME modified;
        DWORD sizeHigh, sizeLow;
        bool directory;
    };
    std::vector<Entry> files_;
    ULONGLONG describeDeadline_ = 0;
    mutable std::mutex mutex_;
    struct CachedFile {
        std::wstring path;
        FILETIME modified{};
        DWORD sizeHigh = 0, sizeLow = 0;
        HANDLE handle = INVALID_HANDLE_VALUE;
    };
    mutable CachedFile cache_;

    void CloseCache() const {
        if (cache_.handle != INVALID_HANDLE_VALUE) {
            CloseHandle(cache_.handle);
            cache_.handle = INVALID_HANDLE_VALUE;
        }
        cache_.path.clear();
    }

    void ClearLocked() {
        CloseCache();
        files_.clear();
        if (files_.capacity() * sizeof(Entry) > 64 * 1024) std::vector<Entry>().swap(files_);
        describeDeadline_ = 0;
    }

    bool Add(const std::wstring& path, const std::wstring& name, std::string& packed) {
        if (GetTickCount64() >= describeDeadline_) return false;
        if (files_.size() >= kMaxClipboardFiles || !SafeClipboardName(name.c_str())) return false;
        WIN32_FILE_ATTRIBUTE_DATA attr{};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attr) ||
            (attr.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) return false;
        FILEDESCRIPTORW fd{};
        fd.dwFlags = FD_ATTRIBUTES | FD_WRITESTIME | FD_UNICODE | FD_PROGRESSUI;
        fd.dwFileAttributes = attr.dwFileAttributes;
        fd.ftLastWriteTime = attr.ftLastWriteTime;
        std::memcpy(fd.cFileName, name.c_str(), (name.size() + 1) * sizeof(wchar_t));
        const bool directory = (attr.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (!directory) {
            fd.dwFlags |= FD_FILESIZE;
            fd.nFileSizeHigh = attr.nFileSizeHigh;
            fd.nFileSizeLow = attr.nFileSizeLow;
        }
        // Send the full descriptor once. Only file validation metadata is
        // needed for subsequent indexed reads.
        packed.append(reinterpret_cast<const char*>(&fd), sizeof(fd));
        files_.push_back({path, fd.ftLastWriteTime, fd.nFileSizeHigh, fd.nFileSizeLow, directory});
        if (!directory) return true;

        WIN32_FIND_DATAW child{};
        HANDLE find = FindFirstFileW((path + L"\\*").c_str(), &child);
        if (find == INVALID_HANDLE_VALUE) return GetLastError() == ERROR_FILE_NOT_FOUND;
        bool ok = true;
        do {
            if (!wcscmp(child.cFileName, L".") || !wcscmp(child.cFileName, L"..")) continue;
            if (!Add(path + L"\\" + child.cFileName, name + L"\\" + child.cFileName, packed)) {
                ok = false;
                break;
            }
        } while (FindNextFileW(find, &child));
        ok = ok && GetLastError() == ERROR_NO_MORE_FILES;
        FindClose(find);
        return ok;
    }

    static bool ReadPending(HANDLE file, std::string& data, uint64_t offset, DWORD timeoutMs) {
        OVERLAPPED overlapped{};
        overlapped.Offset = static_cast<DWORD>(offset & 0xFFFFFFFF);
        overlapped.OffsetHigh = static_cast<DWORD>(offset >> 32);
        overlapped.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!overlapped.hEvent) return false;
        DWORD bytes = 0;
        bool ok = false;
        if (ReadFile(file, data.data(), static_cast<DWORD>(data.size()), &bytes, &overlapped)) {
            ok = bytes == data.size();
        } else if (GetLastError() == ERROR_IO_PENDING) {
            if (WaitForSingleObject(overlapped.hEvent, timeoutMs) == WAIT_OBJECT_0) {
                ok = GetOverlappedResult(file, &overlapped, &bytes, FALSE) != FALSE && bytes == data.size();
            } else {
                // 取消完成前不能返回：OVERLAPPED 与 data 都在栈上，内核若仍在写会踩坏调用栈。
                // MSDN 要求 CancelIoEx 后等到事件置位再释放 OVERLAPPED/缓冲区。
                CancelIoEx(file, &overlapped);
                WaitForSingleObject(overlapped.hEvent, INFINITE);
                GetOverlappedResult(file, &overlapped, &bytes, FALSE);
            }
        }
        CloseHandle(overlapped.hEvent);
        return ok;
    }

public:
    ClipboardFiles() = default;
    ClipboardFiles(const ClipboardFiles& other) {
        std::lock_guard lock(other.mutex_);
        files_ = other.files_;
        describeDeadline_ = other.describeDeadline_;
    }
    ClipboardFiles(ClipboardFiles&& other) {
        std::lock_guard lock(other.mutex_);
        files_ = std::move(other.files_);
        describeDeadline_ = other.describeDeadline_;
    }
    ClipboardFiles& operator=(const ClipboardFiles& other) {
        if (this == &other) return *this;
        std::scoped_lock lock(mutex_, other.mutex_);
        ClearLocked();
        files_ = other.files_;
        describeDeadline_ = other.describeDeadline_;
        return *this;
    }
    ClipboardFiles& operator=(ClipboardFiles&& other) {
        if (this == &other) return *this;
        std::scoped_lock lock(mutex_, other.mutex_);
        ClearLocked();
        files_ = std::move(other.files_);
        describeDeadline_ = other.describeDeadline_;
        return *this;
}
    ~ClipboardFiles() {
        std::lock_guard lock(mutex_);
        CloseCache();
    }

    void Clear() {
        std::lock_guard lock(mutex_);
        ClearLocked();
    }

    bool Describe(const std::vector<std::wstring>& paths, std::string& packed,
                  ULONGLONG budgetMs = kDescribeBudgetMs) {
        std::lock_guard lock(mutex_);
        ClearLocked();
        describeDeadline_ = GetTickCount64() + budgetMs;
        packed.clear();
        if (paths.empty() || paths.size() > kMaxClipboardFiles) return false;
        files_.reserve(paths.size());
        packed.reserve(sizeof(DWORD) + paths.size() * sizeof(FILEDESCRIPTORW));
        packed.resize(sizeof(DWORD));
        for (const auto& path : paths) {
            const auto slash = path.find_last_of(L"\\/");
            if (slash == std::wstring::npos || !Add(path, path.substr(slash + 1), packed)) {
                packed.clear();
                ClearLocked();
                return false;
            }
        }
        const DWORD count = static_cast<DWORD>(files_.size());
        std::memcpy(packed.data(), &count, sizeof(count));
        return true;
    }

    bool Read(DWORD index, bool sizeOnly, uint64_t offset, DWORD length, std::string& data) const {
        std::lock_guard lock(mutex_);
        data.clear();
        if (index >= files_.size()) return false;
        const auto& entry = files_[index];
        if (entry.directory) return false;
        const uint64_t size = (uint64_t(entry.sizeHigh) << 32) | entry.sizeLow;
        if (sizeOnly) {
            data.assign(reinterpret_cast<const char*>(&size), sizeof(size));
            return true;
        }
        if (!length || length > kMaxClipboardRead || offset > size || offset > INT64_MAX) return false;
        // The peer supplies only an index. Never resolve a path from a network request.
        // Reuse the already-verified open handle across consecutive chunk reads instead of
        // doing CreateFile + GetFileInformationByHandle per 16-64 KiB block. FILE_SHARE_DELETE
        // lets the local user delete/rename the file at any time (NTFS keeps it alive for this
        // open handle until we close it on Clear/new offer/failure).
        if (cache_.handle != INVALID_HANDLE_VALUE &&
            (cache_.path != entry.path || cache_.sizeHigh != entry.sizeHigh ||
             cache_.sizeLow != entry.sizeLow || cache_.modified.dwLowDateTime != entry.modified.dwLowDateTime ||
             cache_.modified.dwHighDateTime != entry.modified.dwHighDateTime)) {
            CloseCache();
        }
        if (cache_.handle == INVALID_HANDLE_VALUE) {
            HANDLE file = CreateFileW(entry.path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                                      OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_OVERLAPPED,
                                      nullptr);
            if (file == INVALID_HANDLE_VALUE) return false;
            BY_HANDLE_FILE_INFORMATION info{};
            const bool good = GetFileInformationByHandle(file, &info) &&
                              !(info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) &&
                              info.nFileSizeLow == entry.sizeLow && info.nFileSizeHigh == entry.sizeHigh &&
                              CompareFileTime(&info.ftLastWriteTime, &entry.modified) == 0;
            if (!good) {
                CloseHandle(file);
                return false;
            }
            cache_.handle = file;
            cache_.path = entry.path;
            cache_.modified = entry.modified;
            cache_.sizeHigh = entry.sizeHigh;
            cache_.sizeLow = entry.sizeLow;
        }
        data.resize(static_cast<size_t>(std::min<uint64_t>(length, size - offset)));
        bool ok = data.empty() || ReadPending(cache_.handle, data, offset, kClipboardReadTimeoutMs);
        if (!ok) {
            data.clear();
            CloseCache();
        }
        return ok;
    }
};

} // namespace remote
