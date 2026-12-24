#include "RdpSession.h"
#include "RdpNetworkRates.h"
#include "TextEncoding.h"
#include "WinFile.h"
#include "UsbSelection.h"

#include <algorithm>
#include <chrono>
#include <climits>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>

#include <winsock2.h>
#include <ws2tcpip.h>
#include <mstcpip.h>
#include <windows.h>
#include <timeapi.h>
#include <shlobj.h>
#include <freerdp/error.h>
#include <freerdp/config.h>
#include <freerdp/constants.h>
#include <freerdp/client.h>
#include <freerdp/client/cliprdr.h>
#include <freerdp/freerdp.h>
#include <freerdp/gdi/gdi.h>
#include <freerdp/input.h>
#include <freerdp/settings.h>
#include <winpr/synch.h>

#include "FreeRdpApi.h"
#include "RdpEncodingStats.h"
#include "RdpPointer.h"
#include "RdpClipboardOle.h"
#include "RdpClipboardData.h"
#include "SnapshotPacer.h"
#include "RdpSharedFolder.h"

// FreeRDP 运行库内嵌在 exe 资源中，运行时动态加载，不静态导入任何 FreeRDP DLL。
#define freerdp_client_context_new (GetFreeRdpApi().freerdp_client_context_new)
#define freerdp_client_context_free (GetFreeRdpApi().freerdp_client_context_free)
#define freerdp_client_start (GetFreeRdpApi().freerdp_client_start)
#define freerdp_client_stop (GetFreeRdpApi().freerdp_client_stop)
#define freerdp_connect (GetFreeRdpApi().freerdp_connect)
#define freerdp_disconnect (GetFreeRdpApi().freerdp_disconnect)
#define freerdp_reconnect (GetFreeRdpApi().freerdp_reconnect)
#define freerdp_abort_connect_context (GetFreeRdpApi().abortConnect)
#define freerdp_error_info (GetFreeRdpApi().errorInfo)
#define freerdp_get_last_error (GetFreeRdpApi().freerdp_get_last_error)
#define freerdp_shall_disconnect_context (GetFreeRdpApi().freerdp_shall_disconnect_context)
#define freerdp_get_event_handles (GetFreeRdpApi().freerdp_get_event_handles)
#define freerdp_check_event_handles (GetFreeRdpApi().freerdp_check_event_handles)
#define freerdp_settings_set_bool (GetFreeRdpApi().freerdp_settings_set_bool)
#define freerdp_settings_set_string (GetFreeRdpApi().freerdp_settings_set_string)
#define freerdp_settings_set_uint32 (GetFreeRdpApi().freerdp_settings_set_uint32)
#define freerdp_input_send_keyboard_event (GetFreeRdpApi().freerdp_input_send_keyboard_event)
#define freerdp_input_send_mouse_event (GetFreeRdpApi().freerdp_input_send_mouse_event)
#define freerdp_input_send_extended_mouse_event (GetFreeRdpApi().freerdp_input_send_extended_mouse_event)
#define gdi_init (GetFreeRdpApi().gdi_init)
#define gdi_free (GetFreeRdpApi().gdi_free)

namespace remote {

namespace {

// Winsock belongs to the embedding client, just as it does in wfreerdp's
// GlobalInit callback. Keep it alive until all context cleanup has finished,
// including the context-allocation and connection-failure paths.
class WinsockRuntime final {
public:
    WinsockRuntime() { error_ = WSAStartup(MAKEWORD(2, 2), &data_); }
    ~WinsockRuntime() { if (error_ == 0) WSACleanup(); }
    WinsockRuntime(const WinsockRuntime&) = delete;
    WinsockRuntime& operator=(const WinsockRuntime&) = delete;
    int Error() const { return error_; }

private:
    WSADATA data_{};
    int error_ = 0;
};

// Frame pacing, wait timeouts and the Media Foundation decoder's short waits all
// follow the system timer resolution, which defaults to 15.6 ms.
class TimerResolutionGuard final {
public:
    TimerResolutionGuard() { timeBeginPeriod(1); }
    ~TimerResolutionGuard() { timeEndPeriod(1); }
    TimerResolutionGuard(const TimerResolutionGuard&) = delete;
    TimerResolutionGuard& operator=(const TimerResolutionGuard&) = delete;
};

bool IsCredentialFailure(UINT32 error) {
    switch (error) {
    case FREERDP_ERROR_AUTHENTICATION_FAILED:
    case FREERDP_ERROR_CONNECT_LOGON_FAILURE:
    case FREERDP_ERROR_CONNECT_WRONG_PASSWORD:
    case FREERDP_ERROR_CONNECT_CLIENT_REVOKED:
    case FREERDP_ERROR_CONNECT_ACCESS_DENIED:
    case FREERDP_ERROR_CONNECT_ACCOUNT_RESTRICTION:
    case FREERDP_ERROR_CONNECT_ACCOUNT_LOCKED_OUT:
    case FREERDP_ERROR_CONNECT_ACCOUNT_EXPIRED:
    case FREERDP_ERROR_CONNECT_NO_OR_MISSING_CREDENTIALS:
        return true;
    default:
        return false;
    }
}

std::wstring ConnectionFailureMessage(UINT32 error, bool certificateRejected) {
    const wchar_t* reason = L"远程设备连接失败";
    if (certificateRejected) {
        reason = L"服务器证书未获信任，连接已取消";
    } else {
        switch (error) {
        case FREERDP_ERROR_DNS_ERROR:
        case FREERDP_ERROR_DNS_NAME_NOT_FOUND:
            reason = L"无法解析目标地址，请检查主机名和网络";
            break;
        case FREERDP_ERROR_CONNECT_FAILED:
        case FREERDP_ERROR_CONNECT_TRANSPORT_FAILED:
            reason = L"无法连接目标主机，请检查地址、端口和网络";
            break;
        case FREERDP_ERROR_TLS_CONNECT_FAILED:
            reason = L"TLS 握手或服务器证书校验失败";
            break;
        case FREERDP_ERROR_AUTHENTICATION_FAILED:
        case FREERDP_ERROR_CONNECT_LOGON_FAILURE:
        case FREERDP_ERROR_CONNECT_WRONG_PASSWORD:
            reason = L"登录失败，请检查账号、密码和域";
            break;
        case FREERDP_ERROR_CONNECT_ACCOUNT_LOCKED_OUT:
            reason = L"账户已锁定，请联系管理员";
            break;
        case FREERDP_ERROR_CONNECT_CANCELLED:
            reason = L"连接已取消";
            break;
        default:
            break;
        }
    }
    wchar_t code[32]{};
    std::swprintf(code, std::size(code), L"（错误码 0x%08X）", static_cast<unsigned>(error));
    return std::wstring(reason) + code;
}

// FreeRDP allocates a client context whose first member must be rdpContext.
// The owner pointer lets native callbacks submit decoded frames safely.
struct ClipboardState {
    std::mutex mutex;
    ClipboardOle ole;
    ClipboardFiles local;
    ClipboardOffers offers;
    bool supported = false;
    bool negotiated = false;
    bool localFiles = false;
    bool localOffered = false;
    bool remoteFiles = false;
    DWORD expected = 0;
    UINT32 nextFormat = 0;
    bool nextFiles = false;
    bool stale = false;
};

struct SnapshotState {
    FrameBufferPool buffers;
    PendingDamage damage;
    SnapshotPacer pacer;
    DWORD workerId = GetCurrentThreadId();
    HANDLE wake = nullptr;
    bool inFrame = false;
    ULONGLONG frameStartedAt = 0;
    ULONGLONG damageFirstAt = 0;
    ULONGLONG damageLastAt = 0;
};

// Only constant event names and numeric diagnostics are accepted here.
std::mutex sessionLogLock;
// The decoder waits on the session thread, so the pump needs no context argument.
// Per thread: each session has its own worker and must only pump its own input.
thread_local RdpSession* pumpSession = nullptr;
struct PumpScope {
    RdpSession* previous = nullptr;
    explicit PumpScope(RdpSession* session) : previous(pumpSession) { pumpSession = session; }
    ~PumpScope() { pumpSession = previous; }
};
void NoteInputDepth(std::atomic<unsigned long long>& peak, size_t depth) noexcept {
    unsigned long long current = peak.load(std::memory_order_relaxed);
    const unsigned long long value = static_cast<unsigned long long>(depth);
    while (value > current &&
           !peak.compare_exchange_weak(current, value, std::memory_order_relaxed)) {}
}
template<class... Args>
void SessionLog(DWORD id, const char* format, Args... args) noexcept {
    const DWORD previous = GetLastError();
    try {
        std::scoped_lock guard(sessionLogLock);
        const std::wstring dir = AppDataDirectory();
        if (!dir.empty()) {
            const auto path = dir + L"\\freerdp.log";
            WIN32_FILE_ATTRIBUTE_DATA stat{};
            if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &stat) && stat.nFileSizeLow >= 1048576)
                MoveFileExW(path.c_str(), (path+L".1").c_str(), MOVEFILE_REPLACE_EXISTING);
            SYSTEMTIME now{};
            GetLocalTime(&now);
            char event[384]{}, line[512]{};
            std::snprintf(event, sizeof(event), format, args...);
            const int n = std::snprintf(line, sizeof(line),
                "%04d-%02d-%02d %02d:%02d:%02d.%03d pid=%lu session=%lu %s\r\n",
                now.wYear, now.wMonth, now.wDay, now.wHour, now.wMinute, now.wSecond,
                now.wMilliseconds, GetCurrentProcessId(), id, event);
            if (n>0 && n<int(sizeof(line))) {
                HANDLE f=CreateFileW(path.c_str(), FILE_APPEND_DATA, FILE_SHARE_READ|FILE_SHARE_WRITE,
                                     nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (f!=INVALID_HANDLE_VALUE) {
                    DWORD written{};
                    WriteFile(f,line,n,&written,nullptr);
                    CloseHandle(f);
                }
            }
        }
    } catch (...) {}
    SetLastError(previous);
}

struct FileSendSample {
    uint64_t bytes, calls, sendUs, maxUs;
};

struct FreeRdpContext {
    rdpClientContext common{};
    RdpSession* owner = nullptr;
    pcRdpgfxSurfaceCommand surfaceCommand = nullptr;
    pSurfaceBits surfaceBits = nullptr;
    pBitmapUpdate bitmapUpdate = nullptr;
    pSurfaceFrameMarker surfaceFrameMarker = nullptr;
    SnapshotState* snapshots = nullptr;
    pcRdpgfxEndFrame endFrame = nullptr;
    bool certificateRejected = false;
    bool connectedListener = false;
    bool disconnectedListener = false;
    rdpTransportIo originalIo{};
    pSendChannelData sendChannel = nullptr;
    UINT16 driveId = 0;
    FileSendSample driveSend{};
    SOCKET socket = INVALID_SOCKET;
    PointerStyle pointerStyle = PointerStyle::Arrow;
    bool keepAliveApplied = false;
    DWORD logId = 0;
    UINT32 loggedCodec = ~0u;
    UINT32 loggedLegacyCodec = ~0u;
    volatile LONG usbOpenError = 0, usbAnnounceError = 0;
    volatile LONG usbChannels = 0;
    volatile LONG usbRegistered = 0, usbControl = 0, usbAnnounced = 0;

    ClipboardState* clipboard = nullptr;
    CliprdrClientContext* cliprdr = nullptr;
    volatile LONG clipboardStaleRequested = 0;
    bool clipboardEnabled = false;
    bool clipboardReady = false;
    DWORD clipboardSequence = 0;     // 最近一次已处理的本地剪贴板序号，避免把远程写入的数据再推回远程
    UINT32 pendingRemoteFormat = 0;  // 最近一次向远程请求的格式
};

FreeRdpContext* GetFreeRdpContext(rdpContext* context) {
    return context ? reinterpret_cast<FreeRdpContext*>(context) : nullptr;
}

// FreeRDP drains the static channel queue on the session worker. Measure
// the actual transport call here, not the device thread's enqueue time.
BOOL MeasureFileSend(freerdp* instance, UINT16 channel, const BYTE* data, size_t size) {
    auto* native = GetFreeRdpContext(instance->context);
    if (!channel || channel != native->driveId || !DriveReadPayload(data, size))
        return native->sendChannel(instance, channel, data, size);
    auto& sample = native->driveSend;
    const auto start = std::chrono::steady_clock::now();
    const BOOL ok = native->sendChannel(instance, channel, data, size);
    if (ok) {
        const uint64_t us = std::chrono::duration_cast<std::chrono::microseconds>(
            std::chrono::steady_clock::now() - start).count();
        sample.bytes += size - 20;
        ++sample.calls;
        sample.sendUs += us;
        sample.maxUs = std::max(sample.maxUs, us);
    }
    return ok;
}

void ReportFileSend(FreeRdpContext* native, uint64_t windowUs, const TCP_INFO_v0& tcp) {
    auto& sample = native->driveSend;
    if (!sample.calls) return;
    const auto s = sample;
    sample = {};
    if (s.bytes < 65536) return;
    int buffer = 0, len = sizeof(buffer), applied = 0;
    ULONG ideal = 0;
    DWORD returned = 0;
    const SOCKET sock = native->socket;
    if (sock != INVALID_SOCKET &&
        getsockopt(sock, SOL_SOCKET, SO_SNDBUF, reinterpret_cast<char*>(&buffer), &len) == 0 &&
        WSAIoctl(sock, SIO_IDEAL_SEND_BACKLOG_QUERY, nullptr, 0, &ideal, sizeof(ideal),
                 &returned, nullptr, nullptr) == 0 && returned == sizeof(ideal)) {
        const int target = FileSendBufferTarget(buffer, ideal, s.bytes, s.calls, s.sendUs, windowUs);
        if (target && setsockopt(sock, SOL_SOCKET, SO_SNDBUF,
                                 reinterpret_cast<const char*>(&target), sizeof(target)) == 0)
            applied = target;
    }
    SessionLog(native->logId, "file.send source=drive window_us=%llu bytes=%llu ops=%llu avg_bytes=%llu "
               "send_us=%llu max_us=%llu rtt_us=%lu cwnd=%lu snd_wnd=%lu retrans_total=%lu "
               "sndbuf=%d ideal=%lu applied=%d", windowUs, s.bytes, s.calls,
               s.bytes / s.calls, s.sendUs, s.maxUs, tcp.RttUs, tcp.Cwnd, tcp.SndWnd,
               tcp.BytesRetrans, buffer, ideal, applied);
}

BOOL BeginPaint(rdpContext* context) {
    if (!context || !context->gdi || !context->gdi->primary || !context->gdi->primary->hdc ||
        !context->gdi->primary->hdc->hwnd) return FALSE;
    context->gdi->primary->hdc->hwnd->invalid->null = TRUE;
    context->gdi->primary->hdc->hwnd->ninvalid = 0;
    return TRUE;
}

BOOL DesktopResize(rdpContext* context) {
    if (!context || !context->gdi) return FALSE;
    auto& api = GetFreeRdpApi();
    return api.gdiResize(context->gdi, api.getUint32(context->settings, FreeRDP_DesktopWidth),
                          api.getUint32(context->settings, FreeRDP_DesktopHeight));
}

// ---- CLIPRDR 双向文本、位图和按需文件流 ----
bool SendClipboardFormatList(FreeRdpContext* native, DWORD sequence) {
    // Never consume a sequence while the screenshot writer still owns the clipboard.
    if (!native->cliprdr->ClientFormatList || !OpenClipboard(nullptr)) return false;
    if (GetClipboardSequenceNumber() != sequence) {
        CloseClipboard();
        return false;
    }
    auto& state = *native->clipboard;
    const bool files = state.negotiated && IsClipboardFormatAvailable(CF_HDROP);
    UINT32 ids[6] = {};
    UINT32 count = 0;
    if (IsClipboardFormatAvailable(CF_UNICODETEXT)) ids[count++] = CF_UNICODETEXT;
    if (IsClipboardFormatAvailable(CF_TEXT)) ids[count++] = CF_TEXT;
    if (IsClipboardFormatAvailable(CF_DIB)) ids[count++] = CF_DIB;
    if (IsClipboardFormatAvailable(CF_DIBV5)) ids[count++] = CF_DIBV5;
    CloseClipboard();
    state.local.Clear();
    state.nextFormat = 0;
    state.stale = true;
    state.ole.Invalidate(false);
    state.localFiles = files;
    CLIPRDR_FORMAT formats[6] = {};
    for (UINT32 i = 0; i < count; ++i) {
        formats[i].formatId = ids[i];
        formats[i].formatName = nullptr;
    }
    if (state.localFiles) {
        static char descriptor[] = "FileGroupDescriptorW";
        static char contents[] = "FileContents";
        formats[count++] = {RegisterClipboardFormatW(L"FileGroupDescriptorW"), descriptor};
        formats[count++] = {RegisterClipboardFormatW(L"FileContents"), contents};
    }
    CLIPRDR_FORMAT_LIST list{};
    list.common.msgType = CB_FORMAT_LIST;
    list.common.msgFlags = 0;
    list.common.dataLen = 0;
    list.numFormats = count;
    list.formats = count ? formats : nullptr;
    state.localOffered = native->cliprdr->ClientFormatList(native->cliprdr, &list) == CHANNEL_RC_OK;
    if (state.localOffered) state.offers.Sent(sequence, GetTickCount64());
    return state.localOffered;
}

// 调用方必须持有 clipboard->mutex：撤销上一个桌面的本地剪贴板提供。
void RevokeLocalClipboardOffer(FreeRdpContext* native) {
    auto& state = *native->clipboard;
    // Never forward a delayed response or existing local clipboard to the new desktop.
    state.stale = true;
    state.nextFormat = 0;
    state.localOffered = false;
    state.localFiles = false;
    state.local.Clear();
    state.ole.Invalidate(false);
    native->clipboardSequence = GetClipboardSequenceNumber();
}

void ApplyDeferredClipboardRevocation(FreeRdpContext* native) {
    if (InterlockedExchange(&native->clipboardStaleRequested, 0)) RevokeLocalClipboardOffer(native);
}

bool PollLocalClipboard(FreeRdpContext* native) {
    if (!native || !native->clipboardEnabled) return true;
    std::unique_lock lock(native->clipboard->mutex, std::try_to_lock);
    // Contention on clipboard bookkeeping is not a reason to stall Ctrl+V input.
    if (!lock) return true;
    if (!native->cliprdr || !native->clipboardReady) return true;
    auto& state = *native->clipboard;
    ApplyDeferredClipboardRevocation(native);
    if (!native->owner->IsForeground()) return true;
    const DWORD sequence = GetClipboardSequenceNumber();
    if (sequence && sequence != native->clipboardSequence) {
        if (!state.ole.Owns(sequence) && !SendClipboardFormatList(native, sequence)) return false;
        native->clipboardSequence = sequence;
    }
    return !state.localOffered || !state.offers.Waiting(GetTickCount64());
}

UINT ClipboardFormatListReply(CliprdrClientContext* context, const CLIPRDR_FORMAT_LIST_RESPONSE* reply) {
    auto* native = GetFreeRdpContext(context->rdpcontext);
    auto& state = *native->clipboard;
    std::scoped_lock lock(state.mutex);
    if (state.offers.Reply(reply && (reply->common.msgFlags & CB_RESPONSE_OK), GetClipboardSequenceNumber())
        && state.localOffered) native->clipboardSequence = 0;
    native->owner->NotifyClipboardChange();
    return CHANNEL_RC_OK;
}

UINT SendClipboardCapabilities(CliprdrClientContext* context) {
    if (!context || !context->ClientCapabilities) return CHANNEL_RC_OK;
    CLIPRDR_GENERAL_CAPABILITY_SET general{};
    general.capabilitySetType = CB_CAPSTYPE_GENERAL;
    general.capabilitySetLength = CB_CAPSTYPE_GENERAL_LEN;
    general.version = CB_CAPS_VERSION_2;
    auto* native = GetFreeRdpContext(context->rdpcontext);
    general.generalFlags = CB_USE_LONG_FORMAT_NAMES;
    if (native->clipboard->supported)
        general.generalFlags |= CB_STREAM_FILECLIP_ENABLED | CB_FILECLIP_NO_FILE_PATHS | CB_HUGE_FILE_SUPPORT_ENABLED;
    CLIPRDR_CAPABILITIES capabilities{};
    capabilities.common.msgType = CB_CLIP_CAPS;
    capabilities.common.msgFlags = 0;
    capabilities.common.dataLen = 4 + CB_CAPSTYPE_GENERAL_LEN;
    capabilities.cCapabilitiesSets = 1;
    capabilities.capabilitySets = reinterpret_cast<CLIPRDR_CAPABILITY_SET*>(&general);
    return context->ClientCapabilities(context, &capabilities);
}

UINT ClipboardMonitorReady(CliprdrClientContext* context, const CLIPRDR_MONITOR_READY*) {
    auto* native = context ? GetFreeRdpContext(context->rdpcontext) : nullptr;
    if (!native || !native->clipboardEnabled) return CHANNEL_RC_OK;
    SendClipboardCapabilities(context);
    std::scoped_lock lock(native->clipboard->mutex);
    SessionLog(native->logId, "clipboard.ready file=%d", int(native->clipboard->supported));
    native->clipboardReady = true;
    native->clipboardSequence = GetClipboardSequenceNumber();
    native->clipboard->offers = {};
    native->clipboard->localOffered = false;
    // Start with an empty format list. A previous desktop's clipboard is private to it.
    if (context->ClientFormatList) {
        CLIPRDR_FORMAT_LIST empty{};
        empty.common.msgType = CB_FORMAT_LIST;
        if (context->ClientFormatList(context, &empty) == CHANNEL_RC_OK)
            native->clipboard->offers.Sent(0, GetTickCount64());
    }
    return CHANNEL_RC_OK;
}

UINT ClipboardCapabilities(CliprdrClientContext* context, const CLIPRDR_CAPABILITIES* caps) {
    auto& state = *GetFreeRdpContext(context->rdpcontext)->clipboard;
    if (caps && caps->cCapabilitiesSets && caps->capabilitySets &&
        caps->capabilitySets->capabilitySetType == CB_CAPSTYPE_GENERAL &&
        caps->capabilitySets->capabilitySetLength >= CB_CAPSTYPE_GENERAL_LEN) {
        const auto* general = reinterpret_cast<const CLIPRDR_GENERAL_CAPABILITY_SET*>(caps->capabilitySets);
        std::scoped_lock lock(state.mutex);
        state.negotiated = state.supported && (general->generalFlags & CB_STREAM_FILECLIP_ENABLED);
    }
    return CHANNEL_RC_OK;
}

void RequestClipboardData(FreeRdpContext* native, UINT32 format, bool files) {
    auto* context = native->cliprdr;
    auto& state = *native->clipboard;
    state.stale = false;
    state.remoteFiles = files;
    native->pendingRemoteFormat = format;
    if (format && context->ClientFormatDataRequest) {
        CLIPRDR_FORMAT_DATA_REQUEST request{};
        request.common.msgType = CB_FORMAT_DATA_REQUEST;
        request.common.dataLen = 4;
        request.requestedFormatId = format;
        if (context->ClientFormatDataRequest(context, &request) != CHANNEL_RC_OK)
            native->pendingRemoteFormat = 0;
    }
}

UINT ClipboardServerFormatList(CliprdrClientContext* context, const CLIPRDR_FORMAT_LIST* formatList) {
    if (!context || !formatList) return CHANNEL_RC_OK;
    auto* native = GetFreeRdpContext(context->rdpcontext);
    if (!native || !native->clipboardEnabled) return CHANNEL_RC_OK;

    if (context->ClientFormatListResponse) {
        CLIPRDR_FORMAT_LIST_RESPONSE ack{};
        ack.common.msgType = CB_FORMAT_LIST_RESPONSE;
        ack.common.msgFlags = CB_RESPONSE_OK;
        ack.common.dataLen = 0;
        context->ClientFormatListResponse(context, &ack);
    }

    auto& state = *native->clipboard;
    std::scoped_lock lock(state.mutex);
    if (!native->owner->IsForeground()) return CHANNEL_RC_OK;
    // A local copy can precede the worker wakeup. Do not overwrite it with
    // a delayed server notification or revoke a newer outstanding offer.
    const auto sequence = GetClipboardSequenceNumber();
    if ((sequence && sequence != native->clipboardSequence && !state.ole.Owns(sequence)) ||
        (state.localOffered && state.offers.Waiting(GetTickCount64()))) return CHANNEL_RC_OK;
    state.localOffered = false;
    state.ole.Invalidate(true);
    state.local.Clear();
    state.localFiles = false;
    UINT32 requested = 0;
    bool files = false;
    for (UINT32 i = 0; i < formatList->numFormats; ++i) {
        const auto& format = formatList->formats[i];
        if (state.negotiated && format.formatName && !strcmp(format.formatName, "FileGroupDescriptorW")) {
            requested = format.formatId;
            files = true;
            break;
        }
        const UINT32 id = format.formatId;
        if (id == CF_DIB || (id == CF_DIBV5 && requested != CF_DIB) ||
            (id == CF_UNICODETEXT && !ClipboardBitmap(requested)) || (id == CF_TEXT && !requested))
            requested = id;
    }
    // Pin the sequence observed before the request, including when it must queue.
    // A later screenshot must never become the baseline for a stale response.
    state.expected = sequence;
    // Responses carry no format ID. Serialize requests and discard superseded copies.
    if (native->pendingRemoteFormat) {
        state.nextFormat = requested;
        state.nextFiles = files;
        state.stale = true;
    } else RequestClipboardData(native, requested, files);
    return CHANNEL_RC_OK;
}

std::vector<std::wstring> ClipboardPaths(DWORD& expected) {
    std::vector<std::wstring> paths;
    if (!OpenClipboardWithRetry()) return paths;
    if (GetClipboardSequenceNumber() == expected) {
        HDROP drop = static_cast<HDROP>(GetClipboardData(CF_HDROP));
        // Explorer can render CF_HDROP lazily. While the clipboard is still
        // locked, adopt that sequence so polling does not revoke this offer.
        if (drop) expected = GetClipboardSequenceNumber();
        const UINT count = drop ? DragQueryFileW(drop, 0xffffffff, nullptr, 0) : 0;
        if (count <= kMaxClipboardFiles) {
            for (UINT i = 0; i < count; ++i) {
                const UINT n = DragQueryFileW(drop, i, nullptr, 0);
                std::wstring path(n + 1, 0);
                if (!n || DragQueryFileW(drop, i, path.data(), n + 1) != n) {
                    paths.clear();
                    break;
                }
                path.resize(n);
                paths.push_back(std::move(path));
            }
        }
    }
    CloseClipboard();
    return paths;
}

UINT ClipboardFileRequest(CliprdrClientContext* context, const CLIPRDR_FILE_CONTENTS_REQUEST* request) {
    auto* native = context ? GetFreeRdpContext(context->rdpcontext) : nullptr;
    if (!native || !native->clipboard || !request || !context->ClientFileContentsResponse) return CHANNEL_RC_OK;
    auto& state = *native->clipboard;
    bool allowed = false;
    {
        std::scoped_lock lock(state.mutex);
        ApplyDeferredClipboardRevocation(native);
        allowed = native->owner->ClipboardSelected() && state.localFiles &&
            native->clipboardSequence == GetClipboardSequenceNumber();
    }
    // Read file blocks WITHOUT holding state.mutex: disk/network-drive latency used to
    // block SetForeground and every clipboard state operation for up to 8 seconds.
    // state.local serializes its own file table and handle cache internally.
    std::string data;
    const uint64_t offset = (uint64_t(request->nPositionHigh) << 32) | request->nPositionLow;
    const bool ok = allowed &&
        (request->dwFlags == FILECONTENTS_RANGE || request->dwFlags == FILECONTENTS_SIZE) &&
        state.local.Read(request->listIndex, request->dwFlags == FILECONTENTS_SIZE, offset, request->cbRequested, data);
    CLIPRDR_FILE_CONTENTS_RESPONSE response{};
    response.common.msgType = CB_FILECONTENTS_RESPONSE;
    response.common.msgFlags = ok ? CB_RESPONSE_OK : CB_RESPONSE_FAIL;
    response.streamId = request->streamId;
    response.cbRequested = static_cast<UINT32>(data.size());
    response.common.dataLen = 4 + response.cbRequested;
    response.requestedData = reinterpret_cast<const BYTE*>(data.data());
    return context->ClientFileContentsResponse(context, &response);
}

UINT ClipboardServerFormatDataRequest(CliprdrClientContext* context,
                                      const CLIPRDR_FORMAT_DATA_REQUEST* formatDataRequest) {
    if (!context || !formatDataRequest) return CHANNEL_RC_OK;
    auto* native = GetFreeRdpContext(context->rdpcontext);
    if (!native || !native->clipboardEnabled) return CHANNEL_RC_OK;

    const UINT32 format = formatDataRequest->requestedFormatId;
    const UINT32 fileFormat = RegisterClipboardFormatW(L"FileGroupDescriptorW");
    auto& state = *native->clipboard;
    // Only read text/bitmap/directory and enumerate FILEDESCRIPTORs outside state.mutex;
    // OpenClipboard retries and directory walks must never stall foreground/lock toggles.
    int mode = 0; // 1 = text, 2 = bitmap, 3 = files
    DWORD sequence = 0;
    {
        std::scoped_lock lock(state.mutex);
        ApplyDeferredClipboardRevocation(native);
        sequence = native->clipboardSequence;
        if (native->owner->ClipboardSelected() && state.localOffered &&
            sequence && sequence == GetClipboardSequenceNumber()) {
            if (format == CF_UNICODETEXT || format == CF_TEXT) mode = 1;
            else if (ClipboardBitmap(format)) mode = 2;
            else if (state.localFiles && format == fileFormat) mode = 3;
        }
    }
    std::string data;
    DWORD updatedSequence = sequence;
    if (mode == 1) {
        data = ClipboardTextFromLocal(format);
    } else if (mode == 2) {
        data = ReadLocalClipboardBitmap(format, sequence, &updatedSequence);
    } else if (mode == 3) {
        const auto paths = ClipboardPaths(updatedSequence);
        state.local.Describe(paths, data);
    }
    if (updatedSequence != sequence) {
        std::scoped_lock lock(state.mutex);
        native->clipboardSequence = updatedSequence;
    }

    CLIPRDR_FORMAT_DATA_RESPONSE response{};
    response.common.msgType = CB_FORMAT_DATA_RESPONSE;
    if (!data.empty()) {
        response.common.msgFlags = CB_RESPONSE_OK;
        response.common.dataLen = static_cast<UINT32>(data.size());
        response.requestedFormatData = reinterpret_cast<const BYTE*>(data.data());
    } else {
        response.common.msgFlags = CB_RESPONSE_FAIL;
        response.common.dataLen = 0;
        response.requestedFormatData = nullptr;
    }
    if (context->ClientFormatDataResponse) return context->ClientFormatDataResponse(context, &response);
    return CHANNEL_RC_OK;
}

UINT ClipboardServerFormatDataResponse(CliprdrClientContext* context,
                                       const CLIPRDR_FORMAT_DATA_RESPONSE* formatDataResponse) {
    if (!context || !formatDataResponse) return CHANNEL_RC_OK;
    auto* native = GetFreeRdpContext(context->rdpcontext);
    if (!native || !native->clipboardEnabled) return CHANNEL_RC_OK;

    auto& state = *native->clipboard;
    std::scoped_lock lock(state.mutex);
    const UINT32 format = native->pendingRemoteFormat;
    native->pendingRemoteFormat = 0;
    if (!native->owner->ClipboardSelected()) return CHANNEL_RC_OK;
    if (state.nextFormat) {
        if (state.expected == GetClipboardSequenceNumber())
            RequestClipboardData(native, state.nextFormat, state.nextFiles);
        state.nextFormat = 0;
        return CHANNEL_RC_OK;
    }
    if (!format || state.stale || state.expected != GetClipboardSequenceNumber() ||
        formatDataResponse->common.dataLen > (ClipboardBitmap(format) ? kMaxClipboardBitmap : kMaxClipboardRead)) return CHANNEL_RC_OK;
    if ((formatDataResponse->common.msgFlags & CB_RESPONSE_OK) == 0 || !formatDataResponse->requestedFormatData ||
        formatDataResponse->common.dataLen == 0 || (!state.remoteFiles && !ClipboardBitmap(format) && format != CF_UNICODETEXT && format != CF_TEXT)) {
        return CHANNEL_RC_OK;
    }
    std::string data(reinterpret_cast<const char*>(formatDataResponse->requestedFormatData),
                     formatDataResponse->common.dataLen);
    if (state.remoteFiles) {
        state.ole.Publish(std::move(data), state.expected);
    } else {
        WriteLocalClipboard(format, std::move(data), state.expected, &native->clipboardSequence);
    }
    return CHANNEL_RC_OK;
}

// FreeRDP 3.35 hides these wire IDs in headers built without WITH_GFX_AZURE.
constexpr unsigned kHevc420 = 0x0010, kHevc444 = 0x0012;
UINT TrackEndFrame(RdpgfxClientContext* gfx, const RDPGFX_END_FRAME_PDU* frame) {
    auto* native = GetFreeRdpContext(static_cast<rdpGdi*>(gfx->custom)->context);
    const UINT status = native->endFrame(gfx, frame);
    if (status == CHANNEL_RC_OK) {
        const auto mode = native->owner->DetailsMode();
        if (mode == DetailMode::Frames || mode == DetailMode::Pipeline)
            native->owner->Collect(mode, [&](auto& d) {
                ++d.gfx;
                d.gfxVersion = gfx->ConfirmedCaps.version;
            });
    }
    return status;
}

UINT TrackSurfaceCodec(RdpgfxClientContext* gfx, const RDPGFX_SURFACE_COMMAND* cmd) {
    auto* native = GetFreeRdpContext(static_cast<rdpGdi*>(gfx->custom)->context);
    // GFX may decode on the asynchronous dynamic-channel thread; bind the pump to this
    // session there too so the hardware decoder's wait loop can flush local input.
    PumpScope pumpScope(native ? native->owner : nullptr);
    // One transport PDU can carry a whole batch of GFX commands. Flush queued local input
    // before each command so a click or keystroke never waits behind a multi-frame decode
    // burst; PumpPointerInput returns immediately when nothing is queued.
    if (native && native->owner) native->owner->PumpPointerInput();
    const auto ticks = GetFreeRdpApi().decodeTicks;
    const auto before = ticks ? ticks() : 0;
    const bool measure = native->owner->DetailsMode() == DetailMode::Decode;
    using Clock = std::chrono::steady_clock;
    const auto start = measure ? Clock::now() : Clock::time_point{};
    const UINT status = native->surfaceCommand(gfx, cmd);
    const auto elapsed = ticks ? ticks() - before : 0;
    if (measure) {
        const auto ms = std::chrono::duration<double, std::milli>(Clock::now() - start).count();
        native->owner->Collect(DetailMode::Decode, [ms](auto& d) { ++d.commands; d.gfxMs += ms; });
    }
    if (status != CHANNEL_RC_OK || !cmd) return status;
    const auto codec = cmd->codecId;
    if (native->loggedCodec != codec) {
        native->loggedCodec = codec;
        SessionLog(native->logId, "gfx.codec id=0x%04X", codec);
    }
    const bool hevc = codec == kHevc420 || codec == kHevc444;
    const bool avc = codec == RDPGFX_CODECID_AVC420 || codec == RDPGFX_CODECID_AVC444 ||
                     codec == RDPGFX_CODECID_AVC444v2;
    if (hevc || avc) {
        const auto query = GetFreeRdpApi().decoderHardware;
        const int hw = query ? query(gfx, static_cast<UINT16>(cmd->surfaceId), hevc) : -1;
        static const double ticksPerMs = [] {
            LARGE_INTEGER frequency{};
            QueryPerformanceFrequency(&frequency);
            return frequency.QuadPart / 1000.0;
        }();
        const double decodeMs = elapsed > 0 ? elapsed / ticksPerMs : -1;
        native->owner->RecordDecode(codec, hw, decodeMs);
        if (measure && decodeMs >= 0) {
            native->owner->Collect(DetailMode::Decode, [decodeMs](auto& d) {
                ++d.decodes;
                d.decodeTotalMs += decodeMs;
                d.decodeMaxMs = std::max(d.decodeMaxMs, decodeMs);
            });
        }
        native->owner->Collect(DetailMode::Encoding, [&](auto& d) { CountVideoPayload(d.encoding, *cmd); });
    } else if (codec != RDPGFX_CODECID_ALPHA) {
        const bool software = codec == RDPGFX_CODECID_CAVIDEO || codec == RDPGFX_CODECID_PLANAR ||
                              codec == RDPGFX_CODECID_CLEARCODEC || codec == RDPGFX_CODECID_CAPROGRESSIVE ||
                              codec == RDPGFX_CODECID_CAPROGRESSIVE_V2;
        native->owner->RecordDecode(codec, software ? 0 : -1);
    }
    return status;
}

void ChannelConnected(void* context, const ChannelConnectedEventArgs* event) {
    GetFreeRdpApi().channelConnected(context, event);
    if (!context || !event || !event->name) return;
    // URBDRC has no public pInterface. Track the server's DVC request separately
    // from completion of the USB capability exchange.
    if (_stricmp(event->name, "URBDRC") == 0) {
        auto* native = GetFreeRdpContext(static_cast<rdpContext*>(context));
        SessionLog(native->logId, "usb.channel opened count=%ld", InterlockedIncrement(&native->usbChannels));
        return;
    }
    if (!event->pInterface) return;
    if (std::strcmp(event->name, RDPGFX_DVC_CHANNEL_NAME) == 0) {
        auto* native = GetFreeRdpContext(static_cast<rdpContext*>(context));
        auto* gfx = static_cast<RdpgfxClientContext*>(event->pInterface);
        if (gfx->custom && gfx->SurfaceCommand && gfx->SurfaceCommand != TrackSurfaceCodec) {
            native->owner->RecordDecode(RdpSession::GfxPending, -1);
            native->surfaceCommand = gfx->SurfaceCommand;
            gfx->SurfaceCommand = TrackSurfaceCodec;
            if (gfx->EndFrame) {
                native->endFrame = gfx->EndFrame;
                gfx->EndFrame = TrackEndFrame;
            }
        }
        return;
    }
    if (std::strcmp(event->name, CLIPRDR_SVC_CHANNEL_NAME) != 0) return;
    auto* native = GetFreeRdpContext(static_cast<rdpContext*>(context));
    auto* cliprdr = static_cast<CliprdrClientContext*>(event->pInterface);
    if (!native->clipboardEnabled) return;
    auto& state = *native->clipboard;
    std::scoped_lock lock(state.mutex);
    native->cliprdr = cliprdr;
    native->clipboardReady = false;
    state.supported = state.ole.Start(cliprdr);
    SessionLog(native->logId, "clipboard.channel file=%d", int(state.supported));
    cliprdr->ServerCapabilities = ClipboardCapabilities;
    cliprdr->ServerFileContentsRequest = ClipboardFileRequest;
    cliprdr->MonitorReady = ClipboardMonitorReady;
    cliprdr->ServerFormatList = ClipboardServerFormatList;
    cliprdr->ServerFormatListResponse = ClipboardFormatListReply;
    cliprdr->ServerFormatDataRequest = ClipboardServerFormatDataRequest;
    cliprdr->ServerFormatDataResponse = ClipboardServerFormatDataResponse;
}

void ChannelDisconnected(void* context, const ChannelDisconnectedEventArgs* event) {
    if (context && event && event->name && event->pInterface &&
        std::strcmp(event->name, RDPGFX_DVC_CHANNEL_NAME) == 0) {
        auto* native = GetFreeRdpContext(static_cast<rdpContext*>(context));
        auto* gfx = static_cast<RdpgfxClientContext*>(event->pInterface);
        if (gfx->EndFrame == TrackEndFrame) gfx->EndFrame = native->endFrame;
        if (gfx->SurfaceCommand == TrackSurfaceCodec) gfx->SurfaceCommand = native->surfaceCommand;
        native->owner->RecordDecode(RdpSession::NoCodec, -1);
    }
    GetFreeRdpApi().channelDisconnected(context, event);
    if (!context || !event || !event->name) return;
    if (std::strcmp(event->name, CLIPRDR_SVC_CHANNEL_NAME) != 0) return;
    auto* native = GetFreeRdpContext(static_cast<rdpContext*>(context));
    auto& state = *native->clipboard;
    std::scoped_lock lock(state.mutex);
    if (native->cliprdr) {
        state.ole.Stop(native->cliprdr);
        state.local.Clear();
        state.localFiles = state.negotiated = false;
        state.nextFormat = 0;
        native->cliprdr = nullptr;
    }
    native->clipboardReady = false;
    native->pendingRemoteFormat = 0;
}

BOOL PreConnect(freerdp* instance) {
    auto* native = GetFreeRdpContext(instance->context);
    auto& api = GetFreeRdpApi();
    native->connectedListener = api.subscribe(instance->context->pubSub, "ChannelConnected", ChannelConnected) >= 0;
    native->disconnectedListener = api.subscribe(instance->context->pubSub, "ChannelDisconnected", ChannelDisconnected) >= 0;
    return native->connectedListener && native->disconnectedListener;
}

void AppendBatchEvent(std::vector<FREERDP_INPUT_BATCH_EVENT>& batch, const FREERDP_INPUT_BATCH_EVENT& item) {
    // Only adjacent pure pointer moves may collapse; keys, buttons and wheel stay exact.
    if (item.type == FREERDP_INPUT_BATCH_MOUSE && item.flags == PTR_FLAGS_MOVE &&
        !batch.empty() && batch.back().type == FREERDP_INPUT_BATCH_MOUSE &&
        batch.back().flags == PTR_FLAGS_MOVE) {
        batch.back().x = item.x;
        batch.back().y = item.y;
        return;
    }
    batch.push_back(item);
}

void SendInputBatchNow(rdpInput* input, const std::vector<FREERDP_INPUT_BATCH_EVENT>& batch) {
    if (!input || batch.empty()) return;
    auto& api = GetFreeRdpApi();
    if (api.sendInputBatched) {
        api.sendInputBatched(input, batch.data(), batch.size());
        return;
    }
    for (const auto& item : batch) {
        switch (item.type) {
            case FREERDP_INPUT_BATCH_SYNC:
                api.syncKeyboard(input, item.flags);
                break;
            case FREERDP_INPUT_BATCH_KEYBOARD:
                freerdp_input_send_keyboard_event(input, item.flags, static_cast<UINT8>(item.code));
                break;
            case FREERDP_INPUT_BATCH_UNICODE:
                api.sendUnicode(input, item.flags, item.code);
                break;
            case FREERDP_INPUT_BATCH_EXTENDED_MOUSE:
                freerdp_input_send_extended_mouse_event(input, item.flags, item.x, item.y);
                break;
            default:
                freerdp_input_send_mouse_event(input, item.flags, item.x, item.y);
                break;
        }
    }
}

int ConnectSocket(rdpContext* context, rdpSettings* settings, const char* hostname, int port, DWORD timeout) {
    auto* native = GetFreeRdpContext(context);
    const int descriptor = native->originalIo.TCPConnect(context, settings, hostname, port, timeout);
    native->socket = descriptor < 0 ? INVALID_SOCKET : static_cast<SOCKET>(descriptor);
    if (native->socket != INVALID_SOCKET) {
        // Disable Nagle so small fast-path mouse/key and FrameAck PDUs leave immediately.
        const int noDelay = 1;
        setsockopt(native->socket, IPPROTO_TCP, TCP_NODELAY,
                   reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));
        // Wider socket buffers absorb H.264/AVC444 bursts without receive-window stalls.
        const int rcvBuf = 4 * 1024 * 1024;
        const int sndBuf = 1 * 1024 * 1024;
        setsockopt(native->socket, SOL_SOCKET, SO_RCVBUF,
                   reinterpret_cast<const char*>(&rcvBuf), sizeof(rcvBuf));
        setsockopt(native->socket, SOL_SOCKET, SO_SNDBUF,
                   reinterpret_cast<const char*>(&sndBuf), sizeof(sndBuf));
    }
    return descriptor;
}

BOOL EndPaint(rdpContext* context) {
    FreeRdpContext* native = GetFreeRdpContext(context);
    if (!native || !native->owner || !context->gdi) return FALSE;

    const rdpGdi* gdi = context->gdi;
    if (!gdi->primary_buffer || gdi->width <= 0 || gdi->height <= 0 || gdi->stride <= 0) return TRUE;

    const std::size_t width = static_cast<std::size_t>(gdi->width);
    const std::size_t height = static_cast<std::size_t>(gdi->height);
    const auto* dc = gdi->primary ? gdi->primary->hdc : nullptr;
    const auto* invalid = dc && dc->hwnd ? dc->hwnd->invalid : nullptr;
    // Synchronize/palette updates end a paint without drawing anything. Treating
    // an empty region as a full-screen change repainted the desktop for nothing.
    if (!invalid || invalid->null || invalid->w <= 0 || invalid->h <= 0) return TRUE;
    const auto clamp = [](long long value, std::size_t limit) {
        return static_cast<std::size_t>(std::clamp<long long>(value, 0, static_cast<long long>(limit)));
    };
    const auto left = clamp(invalid->x, width);
    const auto top = clamp(invalid->y, height);
    const auto right = clamp(static_cast<long long>(invalid->x) + invalid->w, width);
    const auto bottom = clamp(static_cast<long long>(invalid->y) + invalid->h, height);
    if (left >= right || top >= bottom) return TRUE;
    const FrameRegion damage{left, top, right, bottom};
    auto& state = *native->snapshots;
    const bool first = !state.damage.pending;
    const ULONGLONG nowMs = GetTickCount64();
    if (first) state.damageFirstAt = nowMs;
    state.damageLastAt = nowMs;
    state.damage.Add(damage, width, height);
    const bool frameOpen = state.inFrame && (nowMs - state.frameStartedAt < 50);
    if (first && !frameOpen && state.wake && GetCurrentThreadId() != state.workerId) SetEvent(state.wake);
    native->owner->Collect(DetailMode::Pipeline, [&](auto& d) {
        ++d.updates;
        // Missing damage forces a full copy, but tells us nothing about changed pixels.
        if (damage.right && damage.right <= width && damage.bottom <= height) {
            d.pixels += width * height;
            d.area += (damage.right - damage.left) * (damage.bottom - damage.top);
        }
    });
    return TRUE;
}

// Called with FreeRDP's update lock after the current batch has finished painting.
bool PublishSnapshot(FreeRdpContext* native, const rdpGdi* gdi, std::chrono::microseconds interval) {
    auto& state = *native->snapshots;
    if (!state.damage.pending || !gdi || !gdi->primary_buffer || gdi->width <= 0 || gdi->height <= 0)
        return true;
    const std::size_t width = gdi->width, height = gdi->height, rowBytes = width * 4;
    const auto start = std::chrono::steady_clock::now();
    std::size_t copied = 0;
    auto storage = state.buffers.Snapshot(gdi->primary_buffer, width, height, gdi->stride,
                                          state.damage.region, &copied);
    const auto damage = state.damage.region;
    state.damage = {};
    // Token-bucket accounting: burst budget for the first two frames, bounded average FPS.
    state.pacer.Published(start, interval);
    if (!storage) return FALSE;

    DirtyFrame frame;
    frame.damage = damage;
    frame.width = static_cast<std::uint32_t>(std::min(width, static_cast<std::size_t>(UINT32_MAX)));
    frame.height = static_cast<std::uint32_t>(std::min(height, static_cast<std::size_t>(UINT32_MAX)));
    frame.stride = static_cast<std::uint32_t>(std::min(rowBytes, static_cast<std::size_t>(UINT32_MAX)));
    frame.pixels = std::shared_ptr<const std::uint8_t>(std::move(storage));
    frame.receivedAt = std::chrono::steady_clock::now();
    native->owner->Collect(DetailMode::Pipeline, [&](auto& d) {
        ++d.copies;
        d.copied += copied;
        d.full += copied == rowBytes * height;
        d.bufferBytes = state.buffers.RetainedBytes();
        d.copyMs += std::chrono::duration<double, std::milli>(frame.receivedAt - start).count();
    });
    native->owner->SubmitFrame(std::move(frame));
    return TRUE;
}

// These updates bypass the RDPEGFX channel. Use the actual bitmap metadata,
// never the user's preferred video codec or decoder.
template<class Callback, class Data>
BOOL MeasureLegacyCommand(FreeRdpContext* native, rdpContext* context, Callback callback, const Data* data) {
    if (native->owner->DetailsMode() != DetailMode::Decode) return callback(context, data);
    const auto start = std::chrono::steady_clock::now();
    const BOOL ok = callback(context, data);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now()-start).count();
    if (ok) native->owner->Collect(DetailMode::Decode, [ms](auto& d) {
        ++d.commands;
        d.gfxMs += ms;
    });
    return ok;
}

BOOL TrackSurfaceBits(rdpContext* context, const SURFACE_BITS_COMMAND* cmd) {
    auto* native = GetFreeRdpContext(context);
    const BOOL ok = MeasureLegacyCommand(native, context, native->surfaceBits, cmd);
    if (!ok || !cmd) return ok;
    const UINT32 key = 0x100000u | cmd->bmp.codecID;
    if (native->loggedLegacyCodec != key) {
        native->loggedLegacyCodec = key;
        SessionLog(native->logId, "legacy.codec src=surface id=0x%04X bpp=%u",
                   unsigned(cmd->bmp.codecID), unsigned(cmd->bmp.bpp));
    }
    switch (cmd->bmp.codecID) {
    case RDP_CODEC_ID_REMOTEFX:
    case RDP_CODEC_ID_IMAGE_REMOTEFX:
        native->owner->RecordDecode(RDPGFX_CODECID_CAVIDEO, 0);
        break;
    case RDP_CODEC_ID_NSCODEC:
        native->owner->RecordDecode(RdpSession::NsCodec, 0);
        break;
    case RDP_CODEC_ID_NONE:
        native->owner->RecordDecode(RDPGFX_CODECID_UNCOMPRESSED, -1);
        break;
    }
    return ok;
}

BOOL TrackBitmapUpdate(rdpContext* context, const BITMAP_UPDATE* bitmap) {
    auto* native = GetFreeRdpContext(context);
    const BOOL ok = MeasureLegacyCommand(native, context, native->bitmapUpdate, bitmap);
    if (ok && bitmap && bitmap->number && bitmap->rectangles) {
        const bool compressed = std::any_of(bitmap->rectangles, bitmap->rectangles + bitmap->number,
            [](const BITMAP_DATA& rect) { return rect.compressed != FALSE; });
        const UINT32 bpp = bitmap->rectangles[0].bitsPerPixel;
        const UINT32 key = 0x200000u | (compressed ? 0x100u : 0u) | (bpp & 0xFFu);
        if (native->loggedLegacyCodec != key) {
            native->loggedLegacyCodec = key;
            SessionLog(native->logId, "legacy.codec src=bitmap compressed=%d bpp=%u",
                       int(compressed), unsigned(bpp));
        }
        native->owner->RecordDecode(compressed ? RdpSession::BitmapCodec : RDPGFX_CODECID_UNCOMPRESSED,
                                    compressed ? 0 : -1);
    }
    return ok;
}

BOOL TrackSurfaceFrameMarker(rdpContext* context, const SURFACE_FRAME_MARKER* marker) {
    auto* native = GetFreeRdpContext(context);
    BOOL ok = TRUE;
    if (native && native->surfaceFrameMarker) ok = native->surfaceFrameMarker(context, marker);
    if (native && native->snapshots && marker) {
        auto& state = *native->snapshots;
        if (marker->frameAction == SURFACECMD_FRAMEACTION_BEGIN) {
            state.inFrame = true;
            state.frameStartedAt = GetTickCount64();
        } else if (marker->frameAction == SURFACECMD_FRAMEACTION_END) {
            state.inFrame = false;
            if (state.damage.pending && state.wake && GetCurrentThreadId() != state.workerId)
                SetEvent(state.wake);
        }
    }
    return ok;
}

BOOL SetRemotePointer(rdpContext* context, rdpPointer* pointer) {
    auto* native = GetFreeRdpContext(context);
    if (pointer && context->gdi)
        native->owner->PublishCursor({MakeRemotePointer(*pointer, &context->gdi->palette), false});
    return TRUE;
}

BOOL PostConnect(freerdp* instance) {
    if (!instance || !instance->context || !instance->context->update) return FALSE;
    // GDI must be initialized after capability negotiation.
    if (!gdi_init(instance, PIXEL_FORMAT_BGRA32)) return FALSE;
    auto* native = GetFreeRdpContext(instance->context);
    auto* update = instance->context->update;
    if (native->pointerStyle == PointerStyle::Remote && instance->context->graphics) {
        rdpPointer prototype{};
        prototype.size = sizeof(rdpPointer);
        prototype.Set = SetRemotePointer;
        prototype.SetNull = [](rdpContext* context) -> BOOL {
            GetFreeRdpContext(context)->owner->PublishCursor({{}, true});
            return TRUE;
        };
        prototype.SetDefault = [](rdpContext* context) -> BOOL {
            GetFreeRdpContext(context)->owner->PublishCursor({});
            return TRUE;
        };
        GetFreeRdpApi().registerPointer(instance->context->graphics, &prototype);
    }
    native->surfaceBits = update->SurfaceBits;
    native->bitmapUpdate = update->BitmapUpdate;
    native->surfaceFrameMarker = update->SurfaceFrameMarker;
    if (native->surfaceBits) update->SurfaceBits = TrackSurfaceBits;
    if (native->bitmapUpdate) update->BitmapUpdate = TrackBitmapUpdate;
    update->SurfaceFrameMarker = TrackSurfaceFrameMarker;
    instance->context->update->BeginPaint = BeginPaint;
    instance->context->update->EndPaint = EndPaint;
    instance->context->update->DesktopResize = DesktopResize;
    return TRUE;
}

std::wstring Widen(const char* value) { return WidenCString(value); }

DWORD ConfirmCertificate(freerdp* instance, const char* host, UINT16 port, const char* commonName,
                         const char* subject, const char* issuer, const char* fingerprint,
                         const char* previousFingerprint, bool changed) {
    if (!instance || !instance->context) return 0;
    auto* native = GetFreeRdpContext(instance->context);
    RdpServerCertificate certificate{Widen(host), port, Widen(commonName), Widen(subject), Widen(issuer),
                                     Widen(fingerprint), Widen(previousFingerprint), changed};
    const bool accepted = native->owner && native->owner->VerifyServerCertificate(certificate);
    native->certificateRejected = !accepted;
    // Accept for this connection only. Never write an unknown certificate
    // into the permanent trust store from this dialog.
    return accepted ? 2 : 0;
}

DWORD VerifyCertificate(freerdp* instance, const char* host, UINT16 port, const char* commonName,
                        const char* subject, const char* issuer, const char* fingerprint, DWORD) {
    return ConfirmCertificate(instance, host, port, commonName, subject, issuer, fingerprint, nullptr, false);
}

DWORD VerifyChangedCertificate(freerdp* instance, const char* host, UINT16 port, const char* commonName,
                               const char* subject, const char* issuer, const char* fingerprint,
                               const char*, const char*, const char* previousFingerprint, DWORD) {
    return ConfirmCertificate(instance, host, port, commonName, subject, issuer, fingerprint,
                              previousFingerprint, true);
}

BOOL LoadChannels(freerdp* instance) {
    if (!instance || !instance->context || !instance->context->channels) return FALSE;
    // 按 settings（含 RedirectClipboard 等）加载 FreeRDP 内置静态/动态通道插件（cliprdr、rdpsnd、drdynvc…）。
    return GetFreeRdpApi().freerdp_client_load_channels(instance);
}

int ClientNew(freerdp* instance, rdpContext*) {
    if (!instance) return 0;
    instance->PreConnect = PreConnect;
    instance->PostConnect = PostConnect;
    instance->LoadChannels = LoadChannels;
    instance->VerifyCertificateEx = VerifyCertificate;
    instance->VerifyChangedCertificateEx = VerifyChangedCertificate;
    return 1;
}

void ClientFree(freerdp*, rdpContext* context) {
    auto* native = GetFreeRdpContext(context);
    // A failed handshake may tear down the context without a channel-disconnected event.
    if (native->clipboard && native->cliprdr) {
        native->clipboard->ole.Stop(nullptr);
        native->cliprdr = nullptr;
    }
    if (native->connectedListener) GetFreeRdpApi().unsubscribe(context->pubSub, "ChannelConnected", ChannelConnected);
    if (native->disconnectedListener) GetFreeRdpApi().unsubscribe(context->pubSub, "ChannelDisconnected", ChannelDisconnected);
}

int ClientStart(rdpContext*) {
    return 0;
}

int ClientStop(rdpContext*) {
    return 0;
}

bool SetString(rdpSettings* settings, FreeRDP_Settings_Keys_String key, const std::string& value) {
    return settings && freerdp_settings_set_string(settings, key, value.c_str()) != FALSE;
}

bool SetBool(rdpSettings* settings, FreeRDP_Settings_Keys_Bool key, bool value) {
    return settings && freerdp_settings_set_bool(settings, key, value ? TRUE : FALSE) != FALSE;
}

bool SetUint32(rdpSettings* settings, FreeRDP_Settings_Keys_UInt32 key, std::uint32_t value) {
    return settings && freerdp_settings_set_uint32(settings, key, value) != FALSE;
}

std::string Narrow(const std::wstring& value) { return NarrowUtf8(value); }

} // namespace

extern "C" __declspec(dllexport) void MyRdpUsbEvent(rdpContext* context, int stage, int value) {
    auto* native = GetFreeRdpContext(context);
    if (!native || !native->logId) return;
    switch (stage) {
    case 0:
        if (value) InterlockedExchange(&native->usbOpenError, value);
        SessionLog(native->logId,"usb.open libusb=%d",value); break;
    case 1:
        if (value>0) InterlockedExchangeAdd(&native->usbRegistered, value);
        SessionLog(native->logId,"usb.register count=%d",value);
        break;
    case 2:
        InterlockedExchange(&native->usbControl,1);
        SessionLog(native->logId,"usb.control opened");
        break;
    case 3:
        if (!value) InterlockedIncrement(&native->usbAnnounced);
        else InterlockedExchange(&native->usbAnnounceError, value);
        SessionLog(native->logId,"usb.announce rc=%d",value);
        break;
    case 4:
        InterlockedExchange(&native->usbControl, 0);
        SessionLog(native->logId,"usb.control closed");
        break;
    case 5:
        SessionLog(native->logId,"usb.listener rc=%d",value);
        break;
    }
}

extern "C" __declspec(dllexport) void MyRdpPumpInput(void) {
    if (pumpSession) pumpSession->PumpPointerInput();
}

extern "C" __declspec(dllexport) void MyRdpDriveStats(rdpContext* context, int direction,
        unsigned long long windowMs, unsigned long long ops, unsigned long long bytes,
        unsigned long long busyUs, unsigned long long peak) {
    auto* native = GetFreeRdpContext(context);
    if (!native || !native->logId || !windowMs || !ops) return;
    const unsigned long long rate = DriveMiBpsX100(bytes, windowMs);
    if (direction == 1)
        SessionLog(native->logId,
            "drive.read window_ms=%llu ops=%llu bytes=%llu busy_us=%llu peak=%llu mibps_x100=%llu",
            windowMs, ops, bytes, busyUs, peak, rate);
    else if (direction == 2)
        SessionLog(native->logId,
            "drive.write window_ms=%llu ops=%llu bytes=%llu busy_us=%llu peak=%llu mibps_x100=%llu",
            windowMs, ops, bytes, busyUs, peak, rate);
}

bool ConfigureSettings(rdpSettings* settings, const RdpSessionOptions& options) {
    if (!settings) return false;

    const std::string host = Narrow(options.target.host);
    const std::string username = Narrow(options.target.username);
    const std::string domain = Narrow(options.target.domain);
    const std::string password = Narrow(options.target.password);
    const auto graphics = GraphicsPolicy(options.graphicsMode, options.display.preferAvc420);
    const bool requireNla = options.preferences.requireNla || options.authMode != RdpAuthMode::Password;
    const bool nla = options.enableNla || requireNla;
    const int idle = options.preferences.keepAliveSeconds;
    // RDPGFX only runs in 32-bpp sessions; genuinely unload the rdpgfx channel at 16/24 bpp
    // (otherwise SupportGraphicsPipeline still opens rdpgfx and the server falls back to
    // block-based Progressive/ClearCodec instead of lossless RDP6 bitmaps).
    const bool session32 = options.display.colorDepth == 32;
    const bool gfxPipeline = graphics.gfx && session32;
    // Lossless RGB GFX is the default for 32-bpp sessions: YUV quantization and
    // 4:2:0 chroma subsampling (including Media Foundation decoding, which only
    // emits 4:2:0 I420/NV12) tint light neutral regions into visible pink blocks
    // (e.g. #ECEFF5 -> #EBEBFB / #F8F4FF). Our patched rdpgfx caps filter uses
    // FreeRDP_GfxProgressive as the switch: FALSE keeps the client on v8/v8.1
    // THINCLIENT so the server cannot pick the lossy YCoCg Progressive codec
    // (0x0009), which 0.2.8 still received on ~50% of surface commands.
    const bool sharp = options.display.preset == QualityPreset::Sharp;
    const bool losslessRgb = sharp || options.display.losslessRgb;
    bool h264Available = false;
#if defined(MYRDP_VIDEO) || defined(WITH_GFX_H264)
    h264Available = gfxPipeline && !losslessRgb;
#endif
    if (host.empty() || options.target.port == 0 || options.display.width == 0 || options.display.height == 0 ||
        options.display.maxFps == 0) {
        return false;
    }

    // Legacy 16/24-bpp auto/GFX sessions cannot use RDPGFX. NSCodec is a lossy YUV codec
    // (colour loss level is at least 1) and its chroma quantisation shows up as tinted
    // blocks around text, so leave these sessions on the lossless RDP6 bitmap path that
    // the Microsoft client uses at 16/24 bpp.
    const bool nsc = false;

    if (!SetString(settings, FreeRDP_ServerHostname, host) ||
        !SetUint32(settings, FreeRDP_ServerPort, options.target.port) ||
        !SetString(settings, FreeRDP_Username, username) ||
        !SetString(settings, FreeRDP_Domain, domain) ||
        !SetUint32(settings, FreeRDP_DesktopWidth, options.display.width) ||
        !SetUint32(settings, FreeRDP_DesktopHeight, options.display.height) ||
        !SetUint32(settings, FreeRDP_ColorDepth, options.display.colorDepth) ||
        !SetBool(settings, FreeRDP_UseCommonStdioCallbacks, false) ||
        !SetBool(settings, FreeRDP_CertificateCallbackPreferPEM, false) ||
        !SetBool(settings, FreeRDP_PromptForCredentials, false) ||
        !SetBool(settings, FreeRDP_NegotiateSecurityLayer, true) ||
        !SetBool(settings, FreeRDP_NlaSecurity, nla) ||
        !SetBool(settings, FreeRDP_ExtSecurity, nla) ||
        !SetBool(settings, FreeRDP_TlsSecurity, !requireNla) ||
        !SetBool(settings, FreeRDP_RdpSecurity, false) ||
        !SetBool(settings, FreeRDP_AutoReconnectionEnabled, options.autoReconnect) ||
        !SetBool(settings, FreeRDP_TcpKeepAlive, idle >= 0) ||
        (idle > 0 && (!SetUint32(settings, FreeRDP_TcpKeepAliveDelay, idle) ||
                      !SetUint32(settings, FreeRDP_TcpKeepAliveInterval, 1)))) {
        return false;
    }

    if (!options.usbIds.empty()) {
        auto& api = GetFreeRdpApi();
        if (!api.addDynamicChannel || !ValidUsbIds(options.usbIds)) return false;
        // Use the plugin parser's explicit device list. VID/PID is the default matching mode.
        const std::string ids = "dev:" + Narrow(options.usbIds);
        const char* args[] = {"urbdrc", ids.c_str()};
        if (!api.addDynamicChannel(settings, 2, args)) return false;
    }
    if (!options.serialPorts.empty()) {
        auto& api = GetFreeRdpApi();
        if (!ValidSerialPorts(options.serialPorts) || !api.addDevice) return false;
        size_t start = 0;
        while (start < options.serialPorts.size()) {
            const size_t end = options.serialPorts.find(L'#', start);
            const std::wstring port = options.serialPorts.substr(
                start, end == std::wstring::npos ? std::wstring::npos : end - start);
            const std::string name = Narrow(port);
            if (name.empty()) return false;
            const char* serial[] = {"serial", name.c_str(), name.c_str()};
            if (!api.addDevice(settings, 3, serial)) return false;
            if (end == std::wstring::npos) break;
            start = end + 1;
        }
    }
    const std::string sharedFolder = Narrow(options.sharedFolder);
    // Register one device directly. RedirectDrives without an explicit list can map every drive.
    if (options.enableDriveRedirection) {
        const char* drive[] = {"drive", "MyRDP", sharedFolder.c_str()};
        auto& api = GetFreeRdpApi();
        if (sharedFolder.empty() || !api.addDevice(settings, 3, drive) ||
            !api.findDevice(settings, "MyRDP")) return false;
    }
    if (!SetBool(settings, FreeRDP_RedirectClipboard, options.enableClipboard) ||
        !SetUint32(settings, FreeRDP_ClipboardFeatureMask, options.enableClipboard ? CLIPRDR_FLAG_DEFAULT_MASK : 0) ||
        !SetBool(settings, FreeRDP_RedirectDrives, false) ||
        !SetBool(settings, FreeRDP_RedirectHomeDrive, false) ||
        !SetBool(settings, FreeRDP_RedirectPrinters, false) ||
        !SetBool(settings, FreeRDP_RedirectSerialPorts, !options.serialPorts.empty()) ||
        !SetBool(settings, FreeRDP_RedirectParallelPorts, false) ||
        !SetBool(settings, FreeRDP_RedirectSmartCards, false) ||
        !SetBool(settings, FreeRDP_AudioPlayback, options.enableAudio) ||
        !SetBool(settings, FreeRDP_AudioCapture, options.enableMicrophone)) {
        return false;
    }

    // AVC444 is controlled separately from AVC420 preference. In AVC420-only mode our
    // patched rdpgfx caps filter only advertises <= v8.1 so the server never selects AVC444.
    const bool avc444 = h264Available && !options.display.preferAvc420;
#ifdef MYRDP_VIDEO
    const bool hardware = h264Available && options.display.enableHardwareDecode;
    const bool hevc = h264Available && options.display.preferHevc;
    // Prefer full-chroma HEVC (4:4:4) whenever HEVC is requested. FreeRDP only raises the
    // HEVC_I444 capability when its decoder supports it, so 4:2:0-only systems still fall
    // back to the negotiated HEVC 4:2:0 / AVC444 path.
    if (!SetBool(settings, FreeRDP_GfxCodecHEVC, hevc) ||
        !SetBool(settings, FreeRDP_GfxCodecHEVC444, hevc)) return false;
#else
    const bool hardware = false;
#endif
    // Per-preset bandwidth/latency tuning:
    // - Sharp: advertise LAN with auto-detect off so RTT jitter never downgrades quality,
    //   keep more frames in flight and use full GFX cache.
    // - DataSaver: advertise broadband-low with minimal in-flight frames to avoid bufferbloat
    //   so mouse control remains responsive, and enable thin-client GFX mode.
    // - Balanced / Custom: keep auto-detect and balanced pipeline defaults.
    const bool dataSaver = options.display.preset == QualityPreset::DataSaver;
    const UINT32 connectionType = sharp ? CONNECTION_TYPE_LAN
                                : dataSaver ? CONNECTION_TYPE_BROADBAND_LOW
                                : CONNECTION_TYPE_AUTODETECT;
    // Disable auto-detect for both Sharp (prevent RTT jitter downgrades) and DataSaver
    // (Windows overrides PERF_DISABLE_WALLPAPER when NETCHAR_AUTODETECT is active).
    const bool networkAutoDetect = !sharp && !dataSaver;
    const UINT32 frameAck = sharp ? 4u : (dataSaver ? 1u : 2u);
    const bool gfxThinClient = dataSaver;
    const bool gfxSmallCache = !sharp && !dataSaver; // Spec forbids combining thinclient & smallcache.

    // FreeRDP 3.35 maps !SoftwareGdi to the HW_ACCEL request on each GFX surface.
    if (!SetBool(settings, FreeRDP_SoftwareGdi, !hardware) || !SetBool(settings, FreeRDP_FastPathOutput, graphics.fastPath) ||
        !SetBool(settings, FreeRDP_FrameMarkerCommandEnabled, true) ||
        !SetBool(settings, FreeRDP_SurfaceFrameMarkerEnabled, true) ||
        !SetUint32(settings, FreeRDP_ConnectionType, connectionType) ||
        !SetBool(settings, FreeRDP_NetworkAutoDetect, networkAutoDetect) ||
        !SetUint32(settings, FreeRDP_FrameAcknowledge, frameAck) ||
        !SetBool(settings, FreeRDP_SupportDisplayControl, options.display.dynamicResolution) ||
        !SetBool(settings, FreeRDP_DynamicResolutionUpdate, options.display.dynamicResolution) ||
        !SetBool(settings, FreeRDP_SupportGraphicsPipeline, gfxPipeline) ||
        !SetBool(settings, FreeRDP_RemoteFxCodec, graphics.remoteFx) ||
        !SetBool(settings, FreeRDP_RemoteFxImageCodec, graphics.remoteFx) ||
        // Bitmap drawing flags are independent of NSCodec, including during GFX fallback.
        // FreeRDP defaults to allowing lossy YCoCg on individual bitmap rectangles.
        !SetBool(settings, FreeRDP_DrawAllowDynamicColorFidelity, false) ||
        !SetBool(settings, FreeRDP_DrawAllowColorSubsampling, false) ||
        !SetBool(settings, FreeRDP_NSCodec, nsc) ||
        !SetBool(settings, FreeRDP_NSCodecAllowSubsampling, false) ||
        !SetBool(settings, FreeRDP_NSCodecAllowDynamicColorFidelity, false) ||
        !SetUint32(settings, FreeRDP_NSCodecColorLossLevel, 1) ||
        !SetBool(settings, FreeRDP_BitmapCacheV3Enabled, nsc) ||
        !SetBool(settings, FreeRDP_GfxThinClient, gfxThinClient) ||
        !SetBool(settings, FreeRDP_GfxSmallCache, gfxSmallCache) ||
        !SetBool(settings, FreeRDP_GfxCodecAV1, false) ||
        !SetBool(settings, FreeRDP_GfxCodecAV2, false) ||
        !SetBool(settings, FreeRDP_GfxSendQoeAck, gfxPipeline && options.qoeFeedback) ||
        !SetBool(settings, FreeRDP_GfxCodecAVCMM, false) ||
        !SetBool(settings, FreeRDP_GfxProgressive, h264Available) ||
        !SetBool(settings, FreeRDP_GfxProgressiveV2, false) ||
        !SetBool(settings, FreeRDP_GfxH264, h264Available) ||
        !SetBool(settings, FreeRDP_GfxAVC444, avc444) ||
        !SetBool(settings, FreeRDP_GfxAVC444v2, avc444)) {
        return false;
    }

    // Multitransport UDP has no per-packet retransmission or ordering guarantee. At
    // 16/24 bpp the server sends large lossless RDP6 bitmap strips, so any UDP loss or
    // reordering leaves half-updated rectangles on screen (tearing) and makes the server
    // keep re-sending refreshes, which shows up as continuously busy traffic. Keep
    // legacy bitmap sessions on reliable ordered TCP (as mstsc does) and allow UDP only
    // for 32-bpp GFX sessions.
    const bool allowUdp = options.preferUdp && gfxPipeline;

    if (!SetBool(settings, FreeRDP_DisableWallpaper, options.display.disableWallpaper) ||
        // Desktop composition != Windows themes: setting DisableThemes sent PERF_DISABLE_THEMING
        // and made the remote desktop revert to the unthemed classic look.
        !SetBool(settings, FreeRDP_DisableThemes, false) ||
        !SetBool(settings, FreeRDP_DisableFullWindowDrag, options.display.disableAnimations) ||
        !SetBool(settings, FreeRDP_DisableMenuAnims, options.display.disableAnimations) ||
        !SetBool(settings, FreeRDP_AllowFontSmoothing, !options.display.disableFontSmoothing) ||
        !SetBool(settings, FreeRDP_AllowDesktopComposition, !options.display.disableDesktopComposition) ||
        !SetBool(settings, FreeRDP_SupportMultitransportUdp, allowUdp) ||
        !SetBool(settings, FreeRDP_SupportMultitransport, allowUdp)) {
        return false;
    }

    if (options.promptCredentials) return false;
    switch (options.authMode) {
    case RdpAuthMode::Password:
        if (password.empty()) return false;
        return SetString(settings, FreeRDP_Password, password);
    case RdpAuthMode::BlankPassword:
        // FreeRDP does not submit an empty password through the normal SAM
        // path. Use the known empty-password NTLM hash with Restricted Admin.
        return SetBool(settings, FreeRDP_ConsoleSession, true) &&
               SetBool(settings, FreeRDP_RestrictedAdminModeRequired, true) &&
               SetString(settings, FreeRDP_PasswordHash, "31d6cfe0d16ae931b73c59d7e0c089c0");
    case RdpAuthMode::RestrictedAdmin: {
        const std::string hash = Narrow(options.restrictedAdminHash);
        if (hash.size() != 32) return false;
        for (const char ch : hash) {
            const bool digit = ch >= '0' && ch <= '9';
            const bool lower = ch >= 'a' && ch <= 'f';
            const bool upper = ch >= 'A' && ch <= 'F';
            if (!digit && !lower && !upper) return false;
        }
        return SetBool(settings, FreeRDP_ConsoleSession, true) &&
               SetBool(settings, FreeRDP_RestrictedAdminModeRequired, true) &&
               SetBool(settings, FreeRDP_RestrictedAdminModeSupported, true) &&
               SetString(settings, FreeRDP_PasswordHash, hash);
    }
    }
    return false;
}


RdpSession::RdpSession() {
    inputReady_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    workerDone_ = CreateEventW(nullptr, TRUE, TRUE, nullptr);
}

RdpSession::~RdpSession() {
    Disconnect();
    if (inputReady_) CloseHandle(inputReady_);
    if (workerDone_) CloseHandle(workerDone_);
}

bool RdpSession::Connect(RdpSessionOptions options, StateCallback stateCallback, FrameCallback frameCallback,
                         CertificateCallback certificateCallback) {
    Disconnect();
    {
        std::scoped_lock lock(mutex_);
        options_ = std::move(options);
        stateCallback_ = std::move(stateCallback);
        frameCallback_ = std::move(frameCallback);
        cursor_ = {};
        cursorDirty_ = false;
        certificateCallback_ = std::move(certificateCallback);
        frameScheduler_.SetMaxFps(options_.display.maxFps);
    }
    frameReady_ = false;
    RecordDecode(RdpSession::NoCodec, -1);
    stopRequested_ = false;
    if (workerDone_) ResetEvent(workerDone_);
    SetState(SessionState::Connecting, L"正在连接远程设备…");
    worker_ = std::thread(&RdpSession::WorkerMain, this);
    return true;
}

void RdpSession::Disconnect() {
    const bool firstRequest = !stopRequested_.exchange(true);
    sharedFolderReady_ = false;
    folderPhase_ = 0;
    if (firstRequest) {
        const unsigned id = sessionId_.load();
        const auto state = state_.load();
        if (id && (state == SessionState::Connecting || state == SessionState::Connected ||
                   state == SessionState::Reconnecting))
            SessionLog(id, "stop request state=%d", int(state));
    }
    if (inputReady_) SetEvent(inputReady_);
    if (worker_.joinable()) {
        // 连接或重连中的 freerdp_connect/freerdp_reconnect 会阻塞在 TCP/协商等待上，用 FreeRDP 的
        // 中止事件让它立即返回，否则 UI 线程会卡在 worker_.join() 直到系统 TCP 超时。
        // 重连开始时 FreeRDP 会重置中止事件，因此等待期间反复触发，避免竞态丢失取消请求。
        // 已连接时不再 abort：它会写入 CONNECT_CANCELLED 并让 check_event_handles 失败，
        // 污染断开原因日志。
        for (;;) {
            const auto state = state_.load();
            if (state == SessionState::Connecting || state == SessionState::Reconnecting) {
                std::scoped_lock lock(contextMutex_);
                if (activeContext_ && GetFreeRdpApi().abortConnect) {
                    GetFreeRdpApi().abortConnect(static_cast<rdpContext*>(activeContext_));
                }
            }
            if (!workerDone_ || WaitForSingleObject(workerDone_, 30) == WAIT_OBJECT_0) break;
        }
        worker_.join();
    }
    frameScheduler_.Reset();
    RecordDecode(NoCodec, -1);
    frameReady_ = false;
    {
        std::scoped_lock lock(mutex_);
        cursor_ = {};
        cursorDirty_ = false;
    }
    {
        std::scoped_lock lock(inputMutex_);
        pendingInput_.clear();
    }
    if (state_ != SessionState::Disconnected) SetState(SessionState::Disconnected, L"已断开");
}

void RdpSession::SetDisplayOptions(RdpDisplayOptions options) {
    std::scoped_lock lock(mutex_);
    options_.display = std::move(options);
    frameScheduler_.SetMaxFps(options_.display.maxFps);
}

std::optional<DirtyFrame> RdpSession::TakeLatestFrame() {
    return frameScheduler_.TakeForRender();
}

SessionState RdpSession::State() const noexcept {
    return state_.load();
}

void RdpSession::SetState(SessionState state, std::wstring message) {
    state_ = state;
    StateCallback callback;
    {
        std::scoped_lock lock(mutex_);
        callback = stateCallback_;
    }
    if (callback) callback(state, message);
}

void RdpSession::PublishCursor(Cursor cursor) {
    FrameCallback wake;
    {
        std::scoped_lock lock(mutex_);
        cursor_ = std::move(cursor);
        if (cursorDirty_.exchange(true) || !IsForeground()) return;
        wake = frameCallback_;
    }
    if (wake) wake();
}

std::optional<RdpSession::Cursor> RdpSession::TakeCursor() {
    if (!cursorDirty_.load()) return {};
    std::scoped_lock lock(mutex_);
    cursorDirty_ = false;
    return cursor_;
}

void RdpSession::SubmitFrame(DirtyFrame frame) {
    frame.sequence = nextFrameSequence_.fetch_add(1, std::memory_order_relaxed);
    const bool wake = frameScheduler_.Submit(std::move(frame));
    frameReady_ = true;
    if (!wake || !IsForeground()) return;
    FrameCallback callback;
    {
        std::scoped_lock lock(mutex_);
        callback = frameCallback_;
    }
    if (callback) callback();
}

void RdpSession::SyncKeyboardLocks(bool caps, bool num, bool scroll, bool kana) {
    InputEvent event;
    event.kind = InputEvent::Kind::SyncLocks;
    event.flags = (caps ? KBD_SYNC_CAPS_LOCK : 0) | (num ? KBD_SYNC_NUM_LOCK : 0) |
                  (scroll ? KBD_SYNC_SCROLL_LOCK : 0) | (kana ? KBD_SYNC_KANA_LOCK : 0);
    std::scoped_lock lock(inputMutex_);
    if (!pendingInput_.empty() && pendingInput_.back().kind == event.kind) {
        pendingInput_.back() = event;
    } else {
        QueueInput(std::move(event), 262);
    }
}

void RdpSession::NotifyClipboardChange() {
    if (inputReady_ && IsForeground()) SetEvent(inputReady_);
}

void RdpSession::OpenSharedFolder() {
    if (IsForeground() && CanOpenSharedFolder() && SharedFolderOpener(folderPhase_).Request() && inputReady_)
        SetEvent(inputReady_);
}

bool RdpSession::QueueInput(InputEvent event, size_t limit) {
    if (pendingInput_.size() >= limit) {
        bool evicted = false;
        for (auto it = pendingInput_.begin(); it != pendingInput_.end(); ++it) {
            if (it->kind != InputEvent::Kind::Mouse || it->flags != PTR_FLAGS_MOVE) continue;
            pendingInput_.erase(it);
            inputEvicted_.fetch_add(1, std::memory_order_relaxed);
            evicted = true;
            break;
        }
        // Only a queue made entirely of presses, releases and wheel steps refuses more.
        if (!evicted && pendingInput_.size() >= limit) {
            inputDropped_.fetch_add(1, std::memory_order_relaxed);
            return false;
        }
    }
    pendingInput_.push_back(event);
    NoteInputDepth(inputPeak_, pendingInput_.size());
    if (pendingInput_.size() == 1 && inputReady_) SetEvent(inputReady_);
    return true;
}

void RdpSession::SendKeyboardEvent(std::uint16_t flags, std::uint8_t code) {
    folderPhase_ = 0;
    std::scoped_lock lock(inputMutex_);
    InputEvent event;
    event.kind = InputEvent::Kind::Keyboard;
    event.flags = flags;
    event.code = code;
    QueueInput(std::move(event), 256);
}

bool RdpSession::VerifyServerCertificate(const RdpServerCertificate& certificate) {
    CertificateCallback callback;
    bool acceptUntrusted = false;
    {
        std::scoped_lock lock(mutex_);
        callback = certificateCallback_;
        acceptUntrusted = options_.acceptUntrustedCertificates;
    }
    if (stopRequested_) return false;
    if (!callback) return acceptUntrusted;
    const bool accepted = callback(certificate);
    return !stopRequested_ && accepted;
}

bool RdpSession::SendMouseEvent(std::uint16_t flags, std::uint16_t x, std::uint16_t y, bool extended) {
    std::scoped_lock lock(inputMutex_);
    if (extended || flags != PTR_FLAGS_MOVE) folderPhase_ = 0;
    if (!extended && flags == PTR_FLAGS_MOVE && !pendingInput_.empty()) {
        InputEvent& last = pendingInput_.back();
        if (last.kind == InputEvent::Kind::Mouse && last.flags == PTR_FLAGS_MOVE) {
            last.x = x;
            last.y = y;
            return true;
        }
    }
    // Reserve space for releasing all five held buttons during a wheel burst.
    const bool release = !(flags & PTR_FLAGS_DOWN) &&
        (extended || (flags & (PTR_FLAGS_BUTTON1 | PTR_FLAGS_BUTTON2 | PTR_FLAGS_BUTTON3)));
    InputEvent event;
    event.kind = extended ? InputEvent::Kind::ExtendedMouse : InputEvent::Kind::Mouse;
    event.flags = flags;
    event.x = x;
    event.y = y;
    return QueueInput(std::move(event), release ? 261 : 256);
}

void RdpSession::PumpPointerInput() {
    std::scoped_lock sendLock(inputSendMutex_);
    if (inputHeld_.load(std::memory_order_acquire)) return;
    std::vector<InputEvent> queued;
    {
        std::scoped_lock lock(inputMutex_);
        if (pendingInput_.empty()) return;
        queued.swap(pendingInput_);
    }
    rdpContext* context = nullptr;
    {
        std::scoped_lock lock(contextMutex_);
        context = static_cast<rdpContext*>(activeContext_);
    }
    std::vector<InputEvent> hold;
    if (context && context->input) {
        std::vector<FREERDP_INPUT_BATCH_EVENT> batch;
        batch.reserve(queued.size());
        bool interactive = false;
        for (const auto& event : queued) {
            FREERDP_INPUT_BATCH_EVENT item{};
            item.flags = event.flags;
            item.code = static_cast<UINT16>(event.code);
            item.x = event.x;
            item.y = event.y;
            if (event.kind == InputEvent::Kind::SyncLocks) item.type = FREERDP_INPUT_BATCH_SYNC;
            else if (event.kind == InputEvent::Kind::Keyboard) item.type = FREERDP_INPUT_BATCH_KEYBOARD;
            else if (event.kind == InputEvent::Kind::ExtendedMouse) item.type = FREERDP_INPUT_BATCH_EXTENDED_MOUSE;
            else item.type = FREERDP_INPUT_BATCH_MOUSE;
            if (event.kind != InputEvent::Kind::Mouse || event.flags != PTR_FLAGS_MOVE) interactive = true;
            AppendBatchEvent(batch, item);
        }
        // Send ALL queued input in FIFO order (keyboard + sync + mouse together). Previously
        // mouse events jumped ahead of held keys and Ctrl/Shift+Click or key-before-click reordered.
        SendInputBatchNow(context->input, batch);
        if (interactive) inputExpedited_.store(true, std::memory_order_release);
    } else {
        hold = std::move(queued);
    }
    if (!hold.empty()) {
        std::scoped_lock lock(inputMutex_);
        pendingInput_.insert(pendingInput_.begin(), hold.begin(), hold.end());
    }
}

void RdpSession::SetForeground(bool enabled, bool minimized) {
    // Explorer reads the stream after the remote window has been minimized.
    // Pause frame delivery without revoking the selected desktop's offer.
    const bool selected = enabled || (minimized && ClipboardSelected());
    if (IsForeground() == enabled && ClipboardSelected() == selected) return;
    if (!enabled) folderPhase_ = 0;
    std::scoped_lock guard(contextMutex_);
    auto* native = GetFreeRdpContext(static_cast<rdpContext*>(activeContext_));
    if (native && native->clipboardEnabled && ClipboardSelected() != selected) {
        clipboardSelected_ = selected;
        foreground_ = enabled;
        auto& state = *native->clipboard;
        std::unique_lock lock(state.mutex, std::try_to_lock);
        // 连接线程可能正在按块读本地文件，界面线程不能陪着等，撤销动作交给它下一次回调补做。
        if (lock) RevokeLocalClipboardOffer(native);
        else InterlockedExchange(&native->clipboardStaleRequested, 1);
    } else {
        clipboardSelected_ = selected;
        foreground_ = enabled;
    }
    if (inputReady_) SetEvent(inputReady_);
}

void RdpSession::ReleaseContext(void* context) {
    if (!context) return;
    {
        std::scoped_lock lock(contextMutex_);
        if (activeContext_ == context) activeContext_ = nullptr;
    }
    // Free outside contextMutex_: channel threads may still be winding down and the
    // input pump briefly takes the lock; holding it across context free can deadlock.
    freerdp_client_context_free(static_cast<rdpContext*>(context));
}

void RdpSession::WorkerMain() {
    struct DoneSignal {
        HANDLE event = nullptr;
        ~DoneSignal() { if (event) SetEvent(event); }
    } doneSignal{static_cast<HANDLE>(workerDone_)};
    TimerResolutionGuard timerResolution;
    PumpScope pump(this);
    WinsockRuntime winsock;
    if (winsock.Error() != 0) {
        SetState(SessionState::Failed, L"Windows 网络初始化失败（Winsock " +
                 std::to_wstring(winsock.Error()) + L"）");
        return;
    }
    if (!EnsureFreeRdpLoaded()) {
        SetState(SessionState::Failed, L"MyRDP 运行库加载失败");
        return;
    }
    RdpSessionOptions options;
    {
        std::scoped_lock lock(mutex_);
        options = options_;
    }
    // Legacy 16/24-bpp bitmap sessions never request a UDP multitransport tunnel:
    // unordered/lossy UDP strips tear large RDP6 bitmap updates and trigger endless
    // server refreshes. Keep the requested flag consistent with ConfigureSettings.
    options.preferUdp = options.preferUdp && options.display.colorDepth == 32 &&
                        GraphicsPolicy(options.graphicsMode, options.display.preferAvc420).gfx;

    static std::atomic<DWORD> nextSession{0};
    const DWORD id = ++nextSession;
    sessionId_ = static_cast<unsigned>(id);
    const ULONGLONG started = GetTickCount64();
retry:
    int serialCount = 0;
    for (wchar_t c : options.serialPorts) if (c == L'#') ++serialCount;
    if (!options.serialPorts.empty()) ++serialCount;
    SessionLog(id,"connect size=%ux%u udp_requested=%d keepalive=%d usb=%d serial=%d wallpaper_off=%d",
               options.display.width, options.display.height, options.preferUdp,
               int(options.preferences.keepAliveSeconds), !options.usbIds.empty(), serialCount,
               options.display.disableWallpaper);
    if (ValidUsbIds(options.usbIds))
        SessionLog(id, "usb.selected vid_pid=%s", Narrow(options.usbIds).c_str());
    RDP_CLIENT_ENTRY_POINTS entryPoints = WINPR_C_ARRAY_INIT;
    entryPoints.Size = sizeof(RDP_CLIENT_ENTRY_POINTS_V1);
    entryPoints.Version = RDP_CLIENT_INTERFACE_VERSION;
    entryPoints.ContextSize = sizeof(FreeRdpContext);
    entryPoints.ClientNew = ClientNew;
    entryPoints.ClientFree = ClientFree;
    entryPoints.ClientStart = ClientStart;
    entryPoints.ClientStop = ClientStop;

    rdpContext* context = freerdp_client_context_new(&entryPoints);
    if (!context) {
        SetState(SessionState::Failed, L"MyRDP 初始化失败");
        return;
    }
    freerdp* instance = context->instance;
    FreeRdpContext* native = GetFreeRdpContext(context);
    ClipboardState clipboard;
    native->clipboard = &clipboard;
    SnapshotState snapshots;
    snapshots.wake = inputReady_;
    native->snapshots = &snapshots;
    native->owner = this;
    native->logId = id;
    native->pointerStyle = options.preferences.pointer;
    native->clipboardEnabled = options.enableClipboard;
    if (instance->SendChannelData && options.enableDriveRedirection) {
        native->sendChannel = instance->SendChannelData;
        instance->SendChannelData = MeasureFileSend;
    }
    {
        std::scoped_lock lock(contextMutex_);
        activeContext_ = context;
    }
    if (const auto* io = GetFreeRdpApi().getIoCallbacks(context)) {
        native->originalIo = *io;
        auto callbacks = *io;
        callbacks.TCPConnect = ConnectSocket;
        if (!GetFreeRdpApi().setIoCallbacks(context, &callbacks)) {
            ReleaseContext(context);
            SetState(SessionState::Failed, L"MyRDP 网络统计初始化失败");
            return;
        }
    }
    {
        std::scoped_lock lock(mutex_);
        networkStatus_ = {};
    }

    if (!ConfigureSettings(context->settings, options)) {
        ReleaseContext(context);
        SessionLog(id,"configuration_failed");
        SetState(SessionState::Failed, L"MyRDP 参数配置失败");
        return;
    }

    if (stopRequested_) {
        ReleaseContext(context);
        return;
    }

    if (freerdp_client_start(context) != 0) {
        ReleaseContext(context);
        SessionLog(id,"channel_start_failed");
        SetState(SessionState::Failed, L"MyRDP 客户端通道初始化失败");
        return;
    }

    if (!freerdp_connect(instance)) {
        const UINT32 error = freerdp_get_last_error(context);
        const bool fallback = options.preferUdp && !native->certificateRejected &&
            error == FREERDP_ERROR_CONNECT_TRANSPORT_FAILED && native->socket != INVALID_SOCKET;
        SessionLog(id,"connect_failed error=0x%08X tcp_open=%d stopped=%d elapsed_ms=%llu",
                   unsigned(error),native->socket!=INVALID_SOCKET, !!stopRequested_, GetTickCount64()-started);
        const std::wstring message = ConnectionFailureMessage(error, native->certificateRejected);
        freerdp_disconnect(instance);
        if (context->gdi) gdi_free(instance);
        freerdp_client_stop(context);
        ReleaseContext(context);
        if (fallback && !stopRequested_) {
            options.preferUdp = false;
            SessionLog(id,"retry tcp_only");
            SetState(SessionState::Reconnecting,L"传输协商中断，正在使用 TCP 重试…");
            goto retry;
        }
        SetState(SessionState::Failed, message);
        return;
    }
    const int idle = options.preferences.keepAliveSeconds;
    // FreeRDP enables SO_KEEPALIVE on Windows but applies the timer settings only on Unix.
    auto applyKeepAlive = [&]() {
        native->keepAliveApplied = false;
        if (native->socket != INVALID_SOCKET && idle > 0 && idle <= 3600) {
            tcp_keepalive values{1, static_cast<ULONG>(idle) * 1000UL, 1000UL};
            DWORD returned = 0;
            native->keepAliveApplied = WSAIoctl(native->socket, SIO_KEEPALIVE_VALS, &values,
                                                sizeof(values), nullptr, 0, &returned, nullptr, nullptr) == 0;
        }
    };
    applyKeepAlive();
    auto& api = GetFreeRdpApi();
    auto logChannelSettings = [&]() {
        native->driveSend = {};
        native->driveId = api.channelId ? api.channelId(instance, "rdpdr") : 0;
        SessionLog(id, "file.transport vc_chunk=%u protocol=%u",
                   unsigned(api.getUint32(context->settings, FreeRDP_VCChunkSize)),
                   unsigned(api.getUint32(context->settings, FreeRDP_SelectedProtocol)));
    };
    logChannelSettings();
    SessionLog(id,"connected size=%ux%u bpp=%u gmode=%d gfx=%d rfx=%d nsc=%d h264=%d avc444=%d hw=%d hevc=%d lossless=%d prog=%d udp=%d conn_type=%u frame_ack=%u perf=0x%08X auto_detect=%d keepalive_applied=%d",
               unsigned(api.getUint32(context->settings,FreeRDP_DesktopWidth)),
               unsigned(api.getUint32(context->settings,FreeRDP_DesktopHeight)),
               unsigned(api.getUint32(context->settings,FreeRDP_ColorDepth)),
               options.graphicsMode,
               int(api.getBool(context->settings,FreeRDP_SupportGraphicsPipeline)),
               int(api.getBool(context->settings,FreeRDP_RemoteFxCodec)),
               int(api.getBool(context->settings,FreeRDP_NSCodec)),
               int(api.getBool(context->settings,FreeRDP_GfxH264)),
               int(api.getBool(context->settings,FreeRDP_GfxAVC444)),
               int(!api.getBool(context->settings,FreeRDP_SoftwareGdi)),
               int(api.getBool(context->settings,FreeRDP_GfxCodecHEVC)),
               int(options.display.preset == QualityPreset::Sharp || options.display.losslessRgb),
               int(api.getBool(context->settings,FreeRDP_GfxProgressive)),
               int(api.getBool(context->settings,FreeRDP_SupportMultitransportUdp)),
               unsigned(api.getUint32(context->settings,FreeRDP_ConnectionType)),
               unsigned(api.getUint32(context->settings,FreeRDP_FrameAcknowledge)),
               unsigned(api.getUint32(context->settings,FreeRDP_PerformanceFlags)),
               int(api.getBool(context->settings,FreeRDP_NetworkAutoDetect)),native->keepAliveApplied);
    sharedFolderReady_ = options.enableDriveRedirection && api.channelId && api.sendUnicode &&
        api.channelId(instance, "rdpdr") != 0 && api.getBool(context->settings, FreeRDP_UnicodeInput);
    SetState(SessionState::Connected, L"远程设备已连接");

    RdpNetworkRates rateSampler;
    auto previousSample = std::chrono::steady_clock::now();
    bool havePreviousSample = false;
    auto sampleNetwork = [&]() {
        const auto now = std::chrono::steady_clock::now();
        const double seconds = std::chrono::duration<double>(now - previousSample).count();
        if (havePreviousSample && seconds < 0.5) return;
        snapshots.buffers.TrimOverflow(now);
        havePreviousSample = true;
        previousSample = now;
        DWORD version = 0, returned = 0;
        TCP_INFO_v0 tcp{};
        RdpNetworkStatus status;
        if (native->socket != INVALID_SOCKET && WSAIoctl(native->socket, SIO_TCP_INFO,
            &version, sizeof(version), &tcp, sizeof(tcp), &returned, nullptr, nullptr) == 0) {
            status.available = true;
            status.rttMs = TcpAckRttMs(tcp.RttUs);
            status.rttAvailable = status.rttMs >= 0;
            const auto rates = rateSampler.Sample(tcp.BytesOut, tcp.BytesIn, seconds);
            status.uploadBytesPerSecond = rates.upload;
            status.downloadBytesPerSecond = rates.download;
            status.bandwidthKbps = static_cast<long>(std::min<double>(LONG_MAX, rates.download * 8 / 1000));
        } else {
            // The next successful sample must establish a fresh byte-counter baseline.
            rateSampler = {};
        }
        const auto windowUs = static_cast<uint64_t>(seconds * 1000000);
        ReportFileSend(native, windowUs, tcp);
        const auto mode = DetailsMode();
        if (IsNetworkDetail(mode)) {
            auto& api = GetFreeRdpApi();
            auto* detect = api.autodetect_get(context);
            UINT64 inPackets = 0, outPackets = 0;
            const bool protocol = mode == DetailMode::Traffic && api.stats && api.stats(context->rdp, nullptr, nullptr, &inPackets, &outPackets);
            const int tunnel = mode == DetailMode::Traffic && api.tunnelState ? int(api.tunnelState(context, TUNNELTYPE_UDPFECR)) : -1;
            Collect(mode, [&](auto& d) {
                d.tcp = status.available;
                if (mode == DetailMode::Latency) {
                    d.serverBaseMs = detect ? detect->netCharBaseRTT : 0;
                    d.serverAverageMs = detect ? detect->netCharAverageRTT : 0;
                    d.rtt.Observe(status.available ? tcp.RttUs : 0);
                    d.minUs = tcp.MinRttUs;
                    d.retrans = tcp.BytesRetrans;
                    d.timeouts = tcp.TimeoutEpisodes;
                    d.reordered = tcp.BytesReordered;
                    d.fast = tcp.FastRetrans;
                    d.dup = tcp.DupAcksIn;
                    return;
                }
                d.protocolId = api.getUint32(context->settings, FreeRDP_SelectedProtocol);
                d.keepAliveSeconds = idle;
                d.keepAliveApplied = native->keepAliveApplied;
                d.tunnel = tunnel;
                d.protocol = protocol;
                d.packetsIn = inPackets;
                d.packetsOut = outPackets;
                d.bandwidthKbps = detect ? detect->netCharBandwidth : 0;
                d.rates = {status.uploadBytesPerSecond, status.downloadBytesPerSecond};
                if (status.available) {
                    d.rx = tcp.BytesIn;
                    d.tx = tcp.BytesOut;
                    d.inFlight = tcp.BytesInFlight;
                    d.cwnd = tcp.Cwnd;
                }
            });
        }
        std::scoped_lock lock(mutex_);
        networkStatus_ = status;
    };
    sampleNetwork();

    std::vector<InputEvent> events;
    ULONGLONG pasteDeadline = 0;
    ULONGLONG lastStallLog = 0;
    ULONGLONG lastActivityAt = GetTickCount64();
    ULONGLONG probeSentAt = 0;
    ULONGLONG probeGapMs = 0;
    bool control = false, shift = false;
    auto drainInput = [&]() {
        std::scoped_lock sendLock(inputSendMutex_);
        if (events.empty()) {
            std::scoped_lock lock(inputMutex_);
            if (pendingInput_.empty()) {
                inputHeld_.store(false, std::memory_order_release);
                return;
            }
            events.swap(pendingInput_);
        }
        if (!context->input) {
            events.clear();
            inputHeld_.store(false, std::memory_order_release);
            return;
        }
        // Announce a fresh copy before sending the keystroke or click that pastes it.
        const bool movesOnly = std::all_of(events.begin(), events.end(), [](const InputEvent& e) {
            return e.kind == InputEvent::Kind::Mouse && e.flags == PTR_FLAGS_MOVE;
        });
        const bool ready = movesOnly || PollLocalClipboard(native);
        // Collect everything that is ready to send into one batched sequence. If a paste
        // must briefly wait for the clipboard FormatList ACK (max 200 ms), flush everything
        // BEFORE it immediately and only hold the paste tail in FIFO order.
        bool nextControl = control, nextShift = shift;
        size_t sendCount = 0;
        for (size_t idx = 0; idx < events.size(); ++idx) {
            const auto& event = events[idx];
            if (event.kind == InputEvent::Kind::Keyboard) {
                const bool down = !(event.flags & KBD_FLAGS_RELEASE);
                if (event.code == RDP_SCANCODE_LCONTROL) nextControl = down;
                if (event.code == RDP_SCANCODE_LSHIFT || event.code == RDP_SCANCODE_RSHIFT) nextShift = down;
                const bool paste = (nextControl && event.code == RDP_SCANCODE_KEY_V) ||
                    (nextShift && event.code == RDP_SCANCODE_CODE(RDP_SCANCODE_INSERT));
                if (down && paste && !ready && IsForeground()) {
                    const auto now = GetTickCount64();
                    if (!pasteDeadline) pasteDeadline = now + 200;
                    if (now < pasteDeadline) break;
                }
                pasteDeadline = 0;
            }
            ++sendCount;
        }
        control = nextControl;
        shift = nextShift;
        if (sendCount) {
            std::vector<FREERDP_INPUT_BATCH_EVENT> batch;
            batch.reserve(sendCount);
            for (size_t i = 0; i < sendCount; ++i) {
                const auto& event = events[i];
                FREERDP_INPUT_BATCH_EVENT item{};
                item.flags = event.flags;
                item.code = event.code;
                item.x = event.x;
                item.y = event.y;
                if (event.kind == InputEvent::Kind::SyncLocks) item.type = FREERDP_INPUT_BATCH_SYNC;
                else if (event.kind == InputEvent::Kind::Keyboard) item.type = FREERDP_INPUT_BATCH_KEYBOARD;
                else if (event.kind == InputEvent::Kind::ExtendedMouse) item.type = FREERDP_INPUT_BATCH_EXTENDED_MOUSE;
                else item.type = FREERDP_INPUT_BATCH_MOUSE;
                AppendBatchEvent(batch, item);
            }
            SendInputBatchNow(context->input, batch);
            // A press, release, wheel step or key can change the remote screen at once.
            // Its echo should not wait for the next paced frame slot.
            if (!movesOnly) inputExpedited_.store(true, std::memory_order_release);
        }
        if (sendCount < events.size()) {
            events.erase(events.begin(), events.begin() + static_cast<std::ptrdiff_t>(sendCount));
            inputHeld_.store(true, std::memory_order_release);
            if (sendCount) {
                const ULONGLONG now = GetTickCount64();
                if (!probeSentAt && now - lastActivityAt > 1500) {
                    probeSentAt = now;
                    probeGapMs = now - lastActivityAt;
                }
                lastActivityAt = now;
            }
            return;
        }
        // A first stroke after an idle gap is the case users report as a laggy cursor.
        if (!events.empty()) {
            const ULONGLONG now = GetTickCount64();
            if (!probeSentAt && now - lastActivityAt > 1500) {
                probeSentAt = now;
                probeGapMs = now - lastActivityAt;
            }
            lastActivityAt = now;
        }
        events.clear();
        inputHeld_.store(false, std::memory_order_release);
    };

    bool suppressed = false, wasVisible = true;
    ULONGLONG lastWaveLogAt = 0;
    SharedFolderOpener folder(folderPhase_);
    HANDLE handles[MAXIMUM_WAIT_OBJECTS] = {};
    bool usbPending = !options.usbIds.empty();
    auto connectedAt = GetTickCount64();
    std::wstring reason = L"远程设备请求断开";
    UINT32 finalError = 0;
    bool udpTunnelReady = false;
    auto waitStop = [&](DWORD ms) {
        const ULONGLONG deadline = GetTickCount64() + ms;
        for (;;) {
            if (stopRequested_) return false;
            const ULONGLONG now = GetTickCount64();
            if (now >= deadline) return true;
            const DWORD remaining = static_cast<DWORD>(std::min<ULONGLONG>(deadline - now, 50));
            if (inputReady_) WaitForSingleObject(inputReady_, remaining);
            else Sleep(remaining);
        }
    };
    for (;;) {
    while (!stopRequested_ && !freerdp_shall_disconnect_context(context)) {
        const ULONGLONG cycleStart = GetTickCount64();
        drainInput();
        if (usbPending && GetTickCount64()-connectedAt>8000) {
            usbPending=false;
            SessionLog(id,"usb.summary registered=%ld control=%ld announced=%ld channels=%ld",
                native->usbRegistered,native->usbControl,native->usbAnnounced,native->usbChannels);
            const LONG openError = InterlockedCompareExchange(&native->usbOpenError, 0, 0);
            const LONG announceError = InterlockedCompareExchange(&native->usbAnnounceError, 0, 0);
            if (openError) SetState(SessionState::Connected, L"USB 设备打开失败，请检查驱动或占用，错误码 " + std::to_wstring(openError));
            else if (!native->usbRegistered) SetState(SessionState::Connected,L"USB 未注册设备，请检查所选型号和本机驱动");
            else if (!native->usbControl) SetState(SessionState::Connected,
                native->usbChannels ? L"USB 通道已打开，控制握手尚未完成" :
                L"USB 通道未建立。请检查被控端 PnP 策略，策略更改后保存工作并重启被控机");
            else if (announceError) SetState(SessionState::Connected, L"USB 通告失败，错误码 " + std::to_wstring(announceError));
            else if (native->usbAnnounced < native->usbRegistered)
                SetState(SessionState::Connected, L"USB 通告尚未完成，已通告 " + std::to_wstring(native->usbAnnounced) +
                         L"/" + std::to_wstring(native->usbRegistered));
        }
        if (IsForeground() && CanOpenSharedFolder() && context->input) {
            folder.Advance(GetTickCount64(),
                [&](UINT16 flags, UINT8 scan) { return freerdp_input_send_keyboard_event(context->input, flags, scan); },
                [&](UINT16 flags, UINT16 ch) { return api.sendUnicode(context->input, flags, ch); });
        }
        const bool visible = IsForeground() || !HasFrame(); // The form waits for the first frame before showing the session.
        auto* update = context->update;
        DWORD timeout = visible ? 100 : 500;
        api.lockUpdate(update);
        auto* gdi = context->gdi;
        const auto w = gdi ? gdi->width : 0;
        const auto h = gdi ? gdi->height : 0;
        if (!visible && wasVisible) {
            // Keep the displayed frame immutable. Resume from the GDI surface.
            frameScheduler_.PauseDelivery();
            snapshots.buffers.TrimIdle();
        }
        if (visible && !wasVisible && w > 0 && h > 0) {
            snapshots.damage.Add({}, w, h);
            snapshots.pacer.Reset();
        }
        wasVisible = visible;
        bool ok = true;
        if (snapshots.damage.pending && visible) {
            const ULONGLONG nowMs = GetTickCount64();
            // A marker-delimited frame should not be published half-way through, but a
            // lost or stalled END marker must never freeze the desktop. Wait at most one
            // display interval plus a small margin before publishing.
            constexpr ULONGLONG kFrameMarkerCapMs = 50;
            const bool frameOpen = snapshots.inFrame && (nowMs - snapshots.frameStartedAt < kFrameMarkerCapMs);
            // Non-GFX (16/24 bpp) updates arrive as several BITMAP_UPDATE strips from one
            // logical frame. Coalesce only strips already in flight: a short quiet window
            // (6 ms) capped at one 60-Hz frame (16 ms). Longer waits let strips from
            // consecutive frames mix on screen and add visible lag instead of helping.
            constexpr ULONGLONG kLegacyQuietMs = 6;
            constexpr ULONGLONG kLegacyWaveCapMs = 16;
            const bool legacyCoalesce = !frameOpen && options.display.colorDepth < 32 &&
                                        !inputExpedited_.load(std::memory_order_acquire) &&
                                        (nowMs - snapshots.damageLastAt < kLegacyQuietMs) &&
                                        (nowMs - snapshots.damageFirstAt < kLegacyWaveCapMs);
            if (frameOpen) {
                timeout = std::min<DWORD>(timeout, 10);
            } else if (legacyCoalesce) {
                const ULONGLONG quietLeft = kLegacyQuietMs - (nowMs - snapshots.damageLastAt);
                const ULONGLONG totalLeft = kLegacyWaveCapMs - (nowMs - snapshots.damageFirstAt);
                timeout = static_cast<DWORD>(std::max<ULONGLONG>(1, std::min<ULONGLONG>({timeout, quietLeft, totalLeft})));
            } else {
                const auto interval = frameScheduler_.SnapshotInterval();
                const auto now = std::chrono::steady_clock::now();
                if (inputExpedited_.exchange(false, std::memory_order_acq_rel)) {
                    // Local input was sent since the last snapshot: let its screen echo through
                    // now instead of holding it for up to one frame interval.
                    snapshots.pacer.Expedite();
                }
                if (snapshots.pacer.Ready(now, interval)) {
                    if (options.display.colorDepth < 32 && nowMs - lastWaveLogAt >= 3000 &&
                        (nowMs - snapshots.damageFirstAt >= 12 || snapshots.inFrame)) {
                        lastWaveLogAt = nowMs;
                        SessionLog(id, "frame.wave bpp=%u wave_ms=%llu quiet_ms=%llu in_frame=%d exp=%d",
                                   options.display.colorDepth,
                                   nowMs - snapshots.damageFirstAt,
                                   nowMs - snapshots.damageLastAt,
                                   int(snapshots.inFrame),
                                   int(inputExpedited_.load(std::memory_order_acquire)));
                    }
                    ok = PublishSnapshot(native, gdi, interval);
                }
                else timeout = static_cast<DWORD>(std::max<int64_t>(1, std::chrono::ceil<std::chrono::milliseconds>(
                    snapshots.pacer.NextWait(interval)).count()));
            }
        }
        api.unlockUpdate(update);
        if (!ok) {
            reason = L"发布桌面画面失败";
            break;
        }
        if (options.pauseBackground && update->SuppressOutput && w > 0 && h > 0 &&
            api.getBool(context->settings, FreeRDP_SuppressOutput)) {
            if (!visible && !suppressed)
                suppressed = update->SuppressOutput(context, FALSE, nullptr) != FALSE;
            else if (visible && suppressed) {
                const RECTANGLE_16 desktop{0, 0, static_cast<UINT16>(w - 1), static_cast<UINT16>(h - 1)};
                if (update->SuppressOutput(context, TRUE, &desktop)) {
                    suppressed = false;
                    if (update->RefreshRect && api.getBool(context->settings, FreeRDP_RefreshRect))
                        update->RefreshRect(context, 1, &desktop);
                }
            }
        }
        const ULONGLONG preWaitMs = GetTickCount64() - cycleStart;
        const DWORD count = freerdp_get_event_handles(context, handles, ARRAYSIZE(handles));
        if (!count || count > ARRAYSIZE(handles) - (inputReady_ ? 1 : 0)) {
            reason = L"事件句柄数量异常 " + std::to_wstring(count);
            break;
        }
        // A local input event wakes an otherwise idle connection immediately.
        if (pasteDeadline) timeout = std::min<DWORD>(timeout, 10);
        if (inputReady_) handles[count] = inputReady_;
        const DWORD waitResult = WaitForMultipleObjects(count + (inputReady_ ? 1 : 0), handles, FALSE, timeout);
        if (waitResult == WAIT_FAILED) {
            const DWORD error = GetLastError();
            SessionLog(id,"wait_failed win32=%lu",error);
            reason = L"等待事件失败，Win32 错误 " + std::to_wstring(error);
            break;
        }
        const ULONGLONG afterWait = GetTickCount64();
        const bool inboundEvent = waitResult >= WAIT_OBJECT_0 && waitResult < WAIT_OBJECT_0 + count;
        // Windows returns the lowest signaled index. Service input even when network data won.
        drainInput();
        const ULONGLONG handleStart = GetTickCount64();
        bool eventsOk = freerdp_check_event_handles(context) != FALSE;
        // For non-GFX (16/24 bpp) sessions, one logical frame can arrive as several
        // BITMAP_UPDATE strips. Drain only already-signaled strips briefly (capped at
        // 8 passes / 16 ms) so the wave is painted together without starving input or
        // letting the network backlog grow.
        if (eventsOk && options.display.colorDepth < 32 &&
            (snapshots.damage.pending || snapshots.inFrame)) {
            for (int burst = 0; burst < 8 && !stopRequested_ && !freerdp_shall_disconnect_context(context); ++burst) {
                if (GetTickCount64() - handleStart >= 16) break;
                const DWORD readyCount = freerdp_get_event_handles(context, handles, ARRAYSIZE(handles));
                if (!readyCount || readyCount > ARRAYSIZE(handles)) break;
                const DWORD poll = WaitForMultipleObjects(readyCount, handles, FALSE, 0);
                if (poll < WAIT_OBJECT_0 || poll >= WAIT_OBJECT_0 + readyCount) break;
                drainInput();
                if (!freerdp_check_event_handles(context)) {
                    eventsOk = false;
                    break;
                }
            }
        }
        const ULONGLONG handleMs = GetTickCount64() - handleStart;
        if (!eventsOk) {
            if (!stopRequested_) {
                SessionLog(id,"event_check_failed error=0x%08X",
                           unsigned(freerdp_get_last_error(context)));
                reason = L"处理远程连接事件失败";
            }
            break;
        }
        if (api.tunnelState &&
            api.tunnelState(context, TUNNELTYPE_UDPFECR) == FREERDP_MULTITRANSPORT_TUNNEL_READY)
            udpTunnelReady = true;
        if (inboundEvent) lastActivityAt = GetTickCount64();
        sampleNetwork();
        drainInput();
        PollLocalClipboard(native);
        const ULONGLONG now = GetTickCount64();
        if (probeSentAt && (inboundEvent || now - probeSentAt > 3000)) {
            if (inboundEvent)
                SessionLog(id, "input.idle_probe gap_ms=%llu echo_ms=%llu handle_ms=%llu",
                           probeGapMs, now - probeSentAt, handleMs);
            else
                SessionLog(id, "input.idle_probe gap_ms=%llu echo_ms=over3000 handle_ms=%llu",
                           probeGapMs, handleMs);
            probeSentAt = 0;
        }
        const ULONGLONG busyMs = preWaitMs + (now - afterWait);
        if ((handleMs >= 150 || busyMs >= 300) && now - lastStallLog >= 1000) {
            lastStallLog = now;
            size_t queued = 0;
            {
                std::scoped_lock lock(inputMutex_);
                queued = pendingInput_.size();
            }
            SessionLog(id,
                       "input.stall handle_ms=%llu busy_ms=%llu queued=%zu dropped=%llu evicted=%llu peak=%llu",
                       handleMs, busyMs, queued,
                       inputDropped_.load(std::memory_order_relaxed),
                       inputEvicted_.load(std::memory_order_relaxed),
                       inputPeak_.load(std::memory_order_relaxed));
        }
    }

    // Capture the session error before reconnect or disconnect resets the context.
    finalError = freerdp_get_last_error(context);
    const UINT32 errorInfo = freerdp_error_info ? freerdp_error_info(instance) : 0;
    SessionLog(id,"end error=0x%08X info=0x%08X stopped=%d udp_tunnel=%d udp_ready=%d online_ms=%llu",
               unsigned(finalError), unsigned(errorInfo), !!stopRequested_,
               api.tunnelState ? int(api.tunnelState(context,TUNNELTYPE_UDPFECR)) : -1,
               int(udpTunnelReady), GetTickCount64()-connectedAt);
    if (stopRequested_) break;

    // A transport drop (including a broken UDP tunnel, which FreeRDP ends by design)
    // reconnects with the server's reconnect cookie, as the Windows client does.
    const bool transportFailed = finalError == FREERDP_ERROR_CONNECT_TRANSPORT_FAILED;
    const bool networkDrop = !finalError || errorInfo == ERRINFO_SUCCESS ||
        errorInfo == ERRINFO_GRAPHICS_SUBSYSTEM_FAILED;
    if (!options.autoReconnect || !(transportFailed || networkDrop) ||
        IsCredentialFailure(finalError)) break;
    if (options.preferUdp) {
        // The UDP tunnel that just failed would be re-established; keep this session on TCP.
        options.preferUdp = false;
        SetBool(context->settings, FreeRDP_SupportMultitransportUdp, false);
        SessionLog(id, "reconnect tcp_only");
    }
    constexpr int kMaxReconnectAttempts = 10;
    bool reconnected = false;
    for (int attempt = 1; attempt <= kMaxReconnectAttempts && !stopRequested_; ++attempt) {
        SetState(SessionState::Reconnecting, L"网络中断，正在重新连接…");
        const DWORD delay = attempt <= 1 ? 300 : static_cast<DWORD>(std::min(3000, attempt * 1000));
        if (!waitStop(delay)) break;
        SessionLog(id, "reconnect attempt=%d error=0x%08X", attempt, unsigned(finalError));
        native->socket = INVALID_SOCKET;
        // The plugin registers devices during freerdp_reconnect. Clear the
        // previous attempt before those callbacks, never after they run.
        InterlockedExchange(&native->usbRegistered, 0);
        InterlockedExchange(&native->usbControl, 0);
        InterlockedExchange(&native->usbAnnounced, 0);
        InterlockedExchange(&native->usbChannels, 0);
        InterlockedExchange(&native->usbOpenError, 0);
        InterlockedExchange(&native->usbAnnounceError, 0);
        if (freerdp_reconnect(instance)) {
            reconnected = true;
            break;
        }
        const UINT32 retryError = freerdp_get_last_error(context);
        const char* retryName = api.lastErrorName ? api.lastErrorName(retryError) : nullptr;
        SessionLog(id, "reconnect_failed attempt=%d error=0x%08X name=%s", attempt, unsigned(retryError),
                   retryName ? retryName : "");
        if (retryError == FREERDP_ERROR_CONNECT_CANCELLED || IsCredentialFailure(retryError)) break;
    }
    if (!reconnected) {
        finalError = freerdp_get_last_error(context);
        break;
    }
    SessionLog(id, "reconnected");
    {
        std::scoped_lock lock(inputMutex_);
        pendingInput_.clear();
    }
    events.clear();
    inputExpedited_.store(false, std::memory_order_release);
    inputHeld_.store(false, std::memory_order_release);
    pasteDeadline = 0;
    control = shift = false;
    applyKeepAlive();
    logChannelSettings();
    rateSampler = {};
    havePreviousSample = false;
    previousSample = std::chrono::steady_clock::now();
    {
        std::scoped_lock lock(mutex_);
        networkStatus_ = {};
    }
    suppressed = false;
    wasVisible = false;
    udpTunnelReady = false;
    connectedAt = GetTickCount64();
    usbPending = !options.usbIds.empty();
    reason = L"远程设备请求断开";
    SetState(SessionState::Connected, L"网络已恢复，重新连接成功");
    } // reconnect loop

    switch (finalError) {
    case FREERDP_ERROR_IDLE_TIMEOUT: reason = L"服务器因会话空闲超时断开"; break;
    case FREERDP_ERROR_DISCONNECTED_BY_OTHER_CONNECTION: reason = L"另一连接接管了会话"; break;
    case FREERDP_ERROR_RPC_INITIATED_DISCONNECT: reason = L"服务器要求断开会话"; break;
    case FREERDP_ERROR_RPC_INITIATED_LOGOFF: reason = L"服务器已注销会话"; break;
    case FREERDP_ERROR_CONNECT_TRANSPORT_FAILED: reason = L"RDP 传输连接中断"; break;
    }
    if (finalError) {
        wchar_t code[32]{};
        std::swprintf(code, std::size(code), L"（错误码 0x%08X）", static_cast<unsigned>(finalError));
        reason += code;
    }
    freerdp_disconnect(instance);
    if (context->gdi) gdi_free(instance);
    freerdp_client_stop(context);
    ReleaseContext(context);
    if (stopRequested_) SetState(SessionState::Disconnected, L"远程设备已断开");
    else SetState(SessionState::Failed, reason);
}

void RdpSession::SetDetails(DetailMode mode) {
    std::scoped_lock lock(detailMutex_, mutex_);
    details_ = {};
    details_.fpsLimit = options_.display.maxFps;
    details_.preferHardware = options_.display.enableHardwareDecode;
    details_.preferHevc = options_.display.preferHevc;
    if (mode == DetailMode::Frames) initialDrops_ = frameScheduler_.DroppedFrames();
    detailMode_ = mode;
}

SessionDetails RdpSession::ReadDetails() {
    std::scoped_lock lock(detailMutex_);
    auto sample = details_;
    if (DetailsMode() == DetailMode::Frames) {
        sample.dropped = frameScheduler_.DroppedFrames() - initialDrops_;
        details_.intervalCount = 0;
    }
    return sample;
}

void RdpSession::RecordDecode(unsigned codec, int hardware, double milliseconds) {
    std::scoped_lock lock(mutex_);
    // A single frame can mix AVC/HEVC with small lossless desktop updates.
    // Only a new video sample or a channel reset replaces the video badges.
    lastCommand_ = codec;
    if (codec == NoCodec || codec == GfxPending) {
        videoCodec_ = NoCodec;
        hardware_ = -1;
        decodeMs_ = -1;
        return;
    }
    if (codec != RDPGFX_CODECID_AVC420 && codec != RDPGFX_CODECID_AVC444 &&
        codec != RDPGFX_CODECID_AVC444v2 && codec != kHevc420 && codec != kHevc444) return;
    if (videoCodec_ != codec || hardware_ != hardware) decodeMs_ = -1;
    if (milliseconds >= 0)
        decodeMs_ = decodeMs_ < 0 ? milliseconds : (decodeMs_ * 7 + milliseconds) / 8;
    videoCodec_ = codec;
    hardware_ = hardware;
}

std::wstring RdpSession::VideoStatus() const {
    return FormatVideoStatus(false);
}

std::wstring RdpSession::FormatVideoStatus(bool compact) const {
    std::scoped_lock lock(mutex_);
    const auto codecId = compact ? videoCodec_ : lastCommand_;
    if (codecId == NoCodec) return {};
    std::wstring label;
    switch (codecId) {
    case RDPGFX_CODECID_AVC420:
    case RDPGFX_CODECID_AVC444:
    case RDPGFX_CODECID_AVC444v2:
    case kHevc420:
    case kHevc444: {
        const std::wstring codec = videoCodec_ == kHevc420 || videoCodec_ == kHevc444 ? L"H.265" : L"H.264";
        const std::wstring mode = hardware_ < 0 ? L"未知" : hardware_ ? L"硬解" : L"软解";
        label = compact ? mode + L"(" + codec + L")" : codec + L"-" + mode;
        if (!compact && hardware_ >= 0 && decodeMs_ >= 0)
            label += decodeMs_ < 0.5 ? L"(<1ms)" : L"(" + std::to_wstring(int(decodeMs_ + 0.5)) + L"ms)";
        break;
    }
    case BitmapCodec: label = L"位图-软解"; break;
    case NsCodec: label = L"NSCodec-软解"; break;
    case RDPGFX_CODECID_CAVIDEO: label = L"RemoteFX-软解"; break;
    case RDPGFX_CODECID_CAPROGRESSIVE:
    case RDPGFX_CODECID_CAPROGRESSIVE_V2: label = L"Progressive-软解"; break;
    case RDPGFX_CODECID_PLANAR: label = L"Planar-软解"; break;
    case RDPGFX_CODECID_CLEARCODEC: label = L"ClearCodec-软解"; break;
    case RDPGFX_CODECID_UNCOMPRESSED: label = L"RGB-未压缩"; break;
    case GfxPending: label = L"GFX-待识别"; break;
    default: label = L"GFX-未知"; break;
    }
    return label;
}

std::wstring RdpSession::VideoStatusWithFps(unsigned fps) const {
    auto label = FormatVideoStatus(true);
    if (label.empty()) {
        if (!HasFrame()) return {};
        label = L"暂无视频";
    }
    return label + L"-" + std::to_wstring(fps) + L" FPS";
}

RdpNetworkStatus RdpSession::NetworkStatus() const {
    std::scoped_lock lock(mutex_);
    return networkStatus_;
}

} // namespace remote
