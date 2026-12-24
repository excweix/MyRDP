#pragma once

#include "TextEncoding.h"
#include <shlobj.h>
#include <string>

namespace remote {

// %APPDATA%\MyRDP，供设置、设备记录和日志共用。
inline std::wstring AppDataDirectory() {
    wchar_t root[MAX_PATH]{};
    const DWORD len = GetEnvironmentVariableW(L"APPDATA", root, MAX_PATH);
    if (!((len && len < MAX_PATH) ||
          SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, root)))) {
        return {};
    }
    CreateDirectoryW(root, nullptr);
    std::wstring dir = std::wstring(root) + L"\\MyRDP";
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir;
}

inline Bytes ReadFileBytes(const std::wstring& path) {
    Bytes content;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return content;
    char buffer[8192];
    DWORD read = 0;
    while (ReadFile(file, buffer, sizeof(buffer), &read, nullptr) && read > 0) {
        content.insert(content.end(), buffer, buffer + read);
    }
    CloseHandle(file);
    return content;
}

// 先写同目录临时文件并落盘，再原子替换目标，写入中途崩溃不会破坏原配置。
inline bool WriteFileBytes(const std::wstring& path, const Bytes& content) {
    if (content.size() > MAXDWORD) return false;
    const std::wstring temp = path + L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    HANDLE file = CreateFileW(temp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    const DWORD size = static_cast<DWORD>(content.size());
    DWORD written = 0;
    bool ok = size == 0 ||
              (WriteFile(file, content.data(), size, &written, nullptr) != 0 && written == size);
    if (ok) ok = FlushFileBuffers(file) != 0;
    CloseHandle(file);
    if (!ok) {
        DeleteFileW(temp.c_str());
        return false;
    }
    if (!MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(temp.c_str());
        return false;
    }
    return true;
}

} // namespace remote
