#pragma once
#include "WinFile.h"

#include <windows.h>

#include <cstdio>

namespace remote {

// 异常终止只留下 WER 记录时无法对应到会话，这里把异常码和模块内偏移直接追加进日志，
// 之后用同一份 MyRDP.exe 的符号表就能还原调用点。
inline LONG WINAPI CrashLogFilter(_EXCEPTION_POINTERS* info) {
    const DWORD previous = GetLastError();
    DWORD code = 0;
    unsigned long long address = 0;
    if (info && info->ExceptionRecord) {
        code = static_cast<DWORD>(info->ExceptionRecord->ExceptionCode);
        address = reinterpret_cast<unsigned long long>(info->ExceptionRecord->ExceptionAddress);
    }
    const unsigned long long base = reinterpret_cast<unsigned long long>(GetModuleHandleW(nullptr));
    const unsigned long long rva = (base && address >= base) ? address - base : 0;
    SYSTEMTIME now{};
    GetLocalTime(&now);
    char line[256]{};
    const int n = std::snprintf(line, sizeof(line),
        "%04d-%02d-%02d %02d:%02d:%02d.%03d pid=%lu crash code=0x%08X rva=0x%llX base=0x%llX tid=%lu\r\n",
        now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond, now.wMilliseconds,
        GetCurrentProcessId(), code, rva, base, GetCurrentThreadId());
    if (n > 0 && n < static_cast<int>(sizeof(line))) {
        const std::wstring dir = AppDataDirectory();
        if (!dir.empty()) {
            HANDLE file = CreateFileW((dir + L"\\freerdp.log").c_str(), FILE_APPEND_DATA,
                                      FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file != INVALID_HANDLE_VALUE) {
                DWORD written = 0;
                WriteFile(file, line, static_cast<DWORD>(n), &written, nullptr);
                CloseHandle(file);
            }
        }
    }
    SetLastError(previous);
    return EXCEPTION_CONTINUE_SEARCH;
}

inline void InstallCrashLog() { SetUnhandledExceptionFilter(CrashLogFilter); }

} // namespace remote
