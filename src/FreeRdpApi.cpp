#include "FreeRdpApi.h"
#include "TextEncoding.h"


#include <cstdint>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

// Public OpenSSL 3 library-context type. The provider entry points are
// resolved dynamically from the same embedded libcrypto as FreeRDP.
struct ossl_lib_ctx_st;

namespace {

struct PayloadEntry {
    int resourceId;
    const wchar_t* name;
};

// 资源 ID 与 CMake 生成的 freerdp_payload.rc 保持一致；顺序即加载顺序（依赖在前）。
const PayloadEntry kPayloads[] = {
    {201, L"libcrypto-3-x64.dll"},
    {202, L"libssl-3-x64.dll"},
    {203, L"libz.dll"},
    {204, L"cjson.dll"},
    {205, L"winpr3.dll"},
    {206, L"freerdp3.dll"},
#ifdef MYRDP_USB
    {209, L"libusb-1.0.dll"},       // HID proxy, forwards WinUSB to the real DLL.
    {210, L"libusb-1.0-real.dll"},  // Required before loading freerdp-client3.
#endif
    {207, L"freerdp-client3.dll"},
    {208, L"legacy.dll"},
};

// 内嵌运行库版本目录；升级 FreeRDP 时同步调整，避免命中旧版本缓存。
constexpr wchar_t kRuntimeDirName[] = MYRDP_RUNTIME_DIR;

constexpr std::uint64_t kFnvOffset = 1469598103934665603ULL;
constexpr std::uint64_t kFnvPrime = 1099511628211ULL;

std::uint64_t HashBytes(const std::uint8_t* data, std::size_t size) {
    std::uint64_t hash = kFnvOffset;
    for (std::size_t i = 0; i < size; ++i) {
        hash ^= data[i];
        hash *= kFnvPrime;
    }
    return hash;
}

bool EnsureDirectory(const std::wstring& path) {
    if (path.empty()) return false;
    const DWORD attrs = GetFileAttributesW(path.c_str());
    if (attrs != INVALID_FILE_ATTRIBUTES) return (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
    const std::size_t pos = path.find_last_of(L"\\/");
    if (pos != std::wstring::npos && pos > 0 && !(pos == 2 && path[1] == L':')) {
        if (!EnsureDirectory(path.substr(0, pos))) return false;
    }
    return CreateDirectoryW(path.c_str(), nullptr) != 0 || GetLastError() == ERROR_ALREADY_EXISTS;
}

std::wstring GetRuntimeDir() {
    wchar_t base[MAX_PATH]{};
    DWORD length = GetEnvironmentVariableW(L"LOCALAPPDATA", base, MAX_PATH);
    std::wstring root;
    if (length > 0 && length < MAX_PATH) {
        root.assign(base, length);
    } else {
        wchar_t temp[MAX_PATH]{};
        length = GetTempPathW(MAX_PATH, temp);
        if (length > 0 && length < MAX_PATH) root.assign(temp, length);
    }
    if (root.empty()) return {};
    if (root.back() != L'\\') root.push_back(L'\\');
    return root + L"MyRDP\\runtime\\" + kRuntimeDirName;
}

bool FileMatches(const std::wstring& path, std::uint64_t expectedHash, DWORD expectedSize) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr,
                              OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER fileSize{};
    bool ok = GetFileSizeEx(file, &fileSize) && fileSize.QuadPart == static_cast<LONGLONG>(expectedSize);
    if (ok) {
        std::uint64_t hash = kFnvOffset;
        std::uint64_t total = 0;
        std::vector<std::uint8_t> buffer(64 * 1024);
        for (;;) {
            DWORD read = 0;
            if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr)) {
                ok = false;
                break;
            }
            if (read == 0) break;
            for (DWORD i = 0; i < read; ++i) {
                hash ^= buffer[i];
                hash *= kFnvPrime;
            }
            total += read;
        }
        ok = ok && total == expectedSize && hash == expectedHash;
    }
    CloseHandle(file);
    return ok;
}

bool ExtractPayload(const PayloadEntry& entry, const std::wstring& dir, std::wstring& outPath) {
    const HRSRC resource = FindResourceW(nullptr, MAKEINTRESOURCEW(entry.resourceId), RT_RCDATA);
    if (!resource) return false;
    const DWORD size = SizeofResource(nullptr, resource);
    HGLOBAL handle = LoadResource(nullptr, resource);
    if (!handle || size == 0) return false;
    const auto* data = static_cast<const std::uint8_t*>(LockResource(handle));
    if (!data) return false;

    const std::uint64_t hash = HashBytes(data, size);
    outPath = dir + L"\\" + entry.name;
    if (FileMatches(outPath, hash, size)) return true;

    wchar_t suffix[32]{};
    swprintf(suffix, 32, L".%lu.tmp", static_cast<unsigned long>(GetCurrentProcessId()));
    const std::wstring tempPath = outPath + suffix;
    HANDLE file = CreateFileW(tempPath.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL,
                              nullptr);
    if (file == INVALID_HANDLE_VALUE) return FileMatches(outPath, hash, size);
    DWORD written = 0;
    bool ok = WriteFile(file, data, size, &written, nullptr) != 0 && written == size;
    if (ok) FlushFileBuffers(file);
    CloseHandle(file);
    if (!ok) {
        DeleteFileW(tempPath.c_str());
        return false;
    }
    if (!MoveFileExW(tempPath.c_str(), outPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tempPath.c_str());
        // 另一实例可能已并发写入同名文件。
        return FileMatches(outPath, hash, size);
    }
    return true;
}

template <typename T>
bool Resolve(HMODULE module, const char* name, T& target) {
    target = reinterpret_cast<T>(reinterpret_cast<void*>(GetProcAddress(module, name)));
    return target != nullptr;
}

bool LoadAndResolve() {
    const std::wstring dir = GetRuntimeDir();
    if (dir.empty() || !EnsureDirectory(dir)) return false;
    for (const auto& entry : kPayloads) {
        std::wstring path;
        if (!ExtractPayload(entry, dir, path)) return false;
        // 加载后常驻进程，不调用 FreeLibrary，避免正在使用的 DLL 被卸载。
        if (!LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH)) return false;
    }

    HMODULE core = GetModuleHandleW(L"freerdp3.dll");
    HMODULE client = GetModuleHandleW(L"freerdp-client3.dll");
    HMODULE crypto = GetModuleHandleW(L"libcrypto-3-x64.dll");
    if (!core || !client || !crypto) return false;

    // OpenSSL's compiled-in module directory belongs to the build machine.
    // Point this process at the extracted provider before WinPR initializes
    // SSL. Environment variables and the user's trust stores are unchanged.
    using SetProviderSearchPath = int (*)(ossl_lib_ctx_st*, const char*);
    SetProviderSearchPath setProviderSearchPath = nullptr;
    if (!Resolve(crypto, "OSSL_PROVIDER_set_default_search_path", setProviderSearchPath)) return false;
    const std::string utf8Dir = remote::NarrowUtf8(dir);
    if (utf8Dir.empty()) return false;
    if (setProviderSearchPath(nullptr, utf8Dir.c_str()) != 1) return false;

    FreeRdpApi api;
    bool ok = true;
    HMODULE winpr = GetModuleHandleW(L"winpr3.dll");
    ok = ok && Resolve(winpr, "PubSub_Subscribe", api.subscribe);
    ok = ok && Resolve(winpr, "PubSub_Unsubscribe", api.unsubscribe);
    ok = ok && Resolve(client, "freerdp_client_OnChannelConnectedEventHandler", api.channelConnected);
    ok = ok && Resolve(client, "freerdp_client_OnChannelDisconnectedEventHandler", api.channelDisconnected);
    ok = ok && Resolve(core, "freerdp_get_io_callbacks", api.getIoCallbacks);
    ok = ok && Resolve(core, "freerdp_set_io_callbacks", api.setIoCallbacks);
    ok = ok && Resolve(core, "freerdp_settings_get_uint32", api.getUint32);
    ok = ok && Resolve(core, "graphics_register_pointer", api.registerPointer);
    ok = ok && Resolve(core, "freerdp_image_copy_from_pointer_data", api.convertPointer);
    Resolve(core, "myrdp_decode_ticks", api.decodeTicks);
    Resolve(core, "freerdp_get_stats", api.stats);
    Resolve(core, "freerdp_multitransport_get_tunnel_state", api.tunnelState);
    ok = ok && Resolve(core, "rdp_update_lock", api.lockUpdate);
    ok = ok && Resolve(core, "rdp_update_unlock", api.unlockUpdate);
    ok = ok && Resolve(core, "freerdp_settings_get_bool", api.getBool);
    Resolve(core, "myrdp_decoder_hw", api.decoderHardware);
    ok = ok && Resolve(core, "gdi_resize", api.gdiResize);
    ok = ok && Resolve(core, "autodetect_get", api.autodetect_get);
    ok = ok && Resolve(client, "freerdp_client_context_new", api.freerdp_client_context_new);
    ok = ok && Resolve(client, "freerdp_client_context_free", api.freerdp_client_context_free);
    ok = ok && Resolve(client, "freerdp_client_load_channels", api.freerdp_client_load_channels);
    ok = ok && Resolve(core, "freerdp_device_collection_find", api.findDevice);
    ok = ok && Resolve(client, "freerdp_client_add_device_channel", api.addDevice);
#ifdef MYRDP_USB
    ok = ok && Resolve(client, "freerdp_client_add_dynamic_channel", api.addDynamicChannel);
#endif
    Resolve(client, "cliprdr_file_context_new", api.file_new);
    Resolve(client, "cliprdr_file_context_free", api.file_free);
    Resolve(client, "cliprdr_file_context_init", api.file_init);
    Resolve(client, "cliprdr_file_context_uninit", api.file_uninit);
    Resolve(client, "cliprdr_file_context_set_local_clipboard_data", api.file_set_local_clipboard_data);
    Resolve(client, "cliprdr_file_context_notify_new_server_format_list", api.file_notify_new_server_format_list);
    Resolve(client, "cliprdr_file_context_notify_new_client_format_list", api.file_notify_new_client_format_list);
    Resolve(client, "cliprdr_file_context_has_local_support", api.file_has_local_support);
    ok = ok && Resolve(client, "freerdp_client_start", api.freerdp_client_start);
    ok = ok && Resolve(client, "freerdp_client_stop", api.freerdp_client_stop);
    ok = ok && Resolve(core, "freerdp_connect", api.freerdp_connect);
    ok = ok && Resolve(core, "freerdp_disconnect", api.freerdp_disconnect);
    ok = ok && Resolve(core, "freerdp_reconnect", api.freerdp_reconnect);
    ok = ok && Resolve(core, "freerdp_abort_connect_context", api.abortConnect);
    ok = ok && Resolve(core, "freerdp_error_info", api.errorInfo);
    ok = ok && Resolve(core, "freerdp_get_last_error", api.freerdp_get_last_error);
    Resolve(core, "freerdp_get_last_error_name", api.lastErrorName);
    ok = ok && Resolve(core, "freerdp_shall_disconnect_context", api.freerdp_shall_disconnect_context);
    ok = ok && Resolve(core, "freerdp_get_event_handles", api.freerdp_get_event_handles);
    ok = ok && Resolve(core, "freerdp_check_event_handles", api.freerdp_check_event_handles);
    ok = ok && Resolve(core, "freerdp_settings_set_bool", api.freerdp_settings_set_bool);
    ok = ok && Resolve(core, "freerdp_settings_set_string", api.freerdp_settings_set_string);
    ok = ok && Resolve(core, "freerdp_settings_set_uint32", api.freerdp_settings_set_uint32);
    Resolve(core, "freerdp_channels_get_id_by_name", api.channelId);
    Resolve(core, "freerdp_input_send_unicode_keyboard_event", api.sendUnicode);
    ok = ok && Resolve(core, "freerdp_input_send_synchronize_event", api.syncKeyboard);
    ok = ok && Resolve(core, "freerdp_input_send_keyboard_event", api.freerdp_input_send_keyboard_event);
    ok = ok && Resolve(core, "freerdp_input_send_mouse_event", api.freerdp_input_send_mouse_event);
    ok = ok && Resolve(core, "freerdp_input_send_extended_mouse_event", api.freerdp_input_send_extended_mouse_event);
    Resolve(core, "freerdp_input_send_batched", api.sendInputBatched);
    ok = ok && Resolve(core, "gdi_init", api.gdi_init);
    ok = ok && Resolve(core, "gdi_free", api.gdi_free);
    if (!ok) return false;
    GetFreeRdpApi() = api;
    return true;
}

}  // namespace

FreeRdpApi& GetFreeRdpApi() {
    static FreeRdpApi api;
    return api;
}

bool EnsureFreeRdpLoaded() {
    static std::mutex mutex;
    static bool attempted = false;
    static bool loaded = false;
    std::scoped_lock lock(mutex);
    if (!attempted) {
        attempted = true;
        loaded = LoadAndResolve();
    }
    return loaded;
}

