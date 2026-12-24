#include <winsock2.h>
#include "RdpSession.h"
#include "RdpWindow.h"
#include "PerformanceTip.h"
#include "SessionList.h"

#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>

struct ossl_lib_ctx_st;

namespace {
HWND certificateOwner = nullptr;
WPARAM certificateDecision = IDNO;
bool certificateDialogSeen = false;

bool ProvidersAvailable() {
    HMODULE crypto = GetModuleHandleW(L"libcrypto-3-x64.dll");
    using Available = int (*)(ossl_lib_ctx_st*, const char*);
    const auto available = reinterpret_cast<Available>(GetProcAddress(crypto, "OSSL_PROVIDER_available"));
    return available && available(nullptr, "default") == 1 && available(nullptr, "legacy") == 1;
}

void CALLBACK AnswerTestCertificate(HWND, UINT, UINT_PTR, DWORD) {
    EnumThreadWindows(GetCurrentThreadId(), [](HWND window, LPARAM) -> BOOL {
        wchar_t className[32]{};
        GetClassNameW(window, className, 32);
        if (GetWindow(window, GW_OWNER) == certificateOwner && std::wstring(className) == L"#32770") {
            certificateDialogSeen = true;
            PostMessageW(window, WM_COMMAND, certificateDecision, 0);
        }
        return TRUE;
    }, 0);
}
}

int CheckWindowAdapter(remote::RdpSessionOptions options, const std::string& mode) {
    const bool cancelCertificate = mode == "ui-certificate-cancel";
    const bool certificateTest = mode != "ui-transport";
    const DWORD uiThread = GetCurrentThreadId();
    bool terminal = false;
    bool correctThread = true;
    HWND owner = CreateWindowExW(0, L"STATIC", L"RDP adapter test", WS_OVERLAPPED,
                                   0, 0, 640, 480, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!owner) return 10;
    remote::RdpWindowSession session;
    const RECT bounds{0, 0, 640, 480};
    if (!session.Open(owner, bounds, [&](remote::RdpWindowState state, const std::wstring&) {
            correctThread = correctThread && GetCurrentThreadId() == uiThread;
            if (state == remote::RdpWindowState::Failed) terminal = true;
        })) return 11;
    remote::RdpFeatureOptions features;
    features.enableNla = !certificateTest;
    features.preferences.requireNla = mode == "ui-require-nla";
    if (mode == "ui-certificate-reject")
        features.preferences.certificate = remote::CertificatePolicy::Reject;
    if (cancelCertificate)
        features.preferences.certificate = remote::CertificatePolicy::Confirm;
    features.enableAudio = false;
    features.enableClipboard = false;
    if (!session.Connect(options.target, options.display, false, features)) return 12;
    HWND frame = GetWindow(session.Window(), GW_CHILD);
    const ULONGLONG deadline = GetTickCount64() + 10000;
    bool pendingCertificate = false;
    while (GetTickCount64() < deadline && !terminal) {
        MSG message{};
        if (cancelCertificate) {
            if (PeekMessageW(&message, frame, WM_APP + 0x2F3, WM_APP + 0x2F3, PM_NOREMOVE)) {
                pendingCertificate = true;
                break;
            }
        } else {
            while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
                TranslateMessage(&message);
                DispatchMessageW(&message);
            }
        }
        Sleep(10);
    }
    if (!terminal && !pendingCertificate) std::_Exit(13);
    if (cancelCertificate && !pendingCertificate) return 18;
    const ULONGLONG closeStart = GetTickCount64();
    session.Close();
    KillTimer(owner, 1);
    DestroyWindow(owner);
    if (!correctThread) return 14;
    if (GetTickCount64() - closeStart > 2000) return 15;
    if (certificateDialogSeen) return 16;
    if (!ProvidersAvailable()) return 17;
    return 0;
}

// Cancelling a connection that is blocked in the TCP/negotiation wait must
// return promptly. The server side accepts the socket and never answers.
int CheckCancelWhileConnecting(const std::string& host, unsigned long port, bool multi) {
    remote::RdpSessionOptions options;
    for (const char ch : host) options.target.host.push_back(ch);
    options.target.port = static_cast<std::uint16_t>(port);
    options.target.username = L"local-transport-test";
    options.target.password = L"unused-local-test-password";
    options.enableClipboard = false;
    options.enableAudio = false;
    options.autoReconnect = false;
    options.enableNla = false;

    if (multi) {
        // Keep visible test windows and focus changes off the interactive desktop.
        auto station = CreateWindowStationW(nullptr, 0, WINSTA_ALL_ACCESS, nullptr);
        if (!station || !SetProcessWindowStation(station)) return 77;
        auto desktop = CreateDesktopW(L"PrivateSessionTest", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
        if (!desktop || !SetThreadDesktop(desktop)) return 77;
    }
    HWND owner = CreateWindowExW(0, L"STATIC", L"RDP cancel test", WS_OVERLAPPED,
                                   0, 0, 640, 480, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!owner) return 10;
    remote::SessionList<remote::RdpWindowSession> sessions;
    auto& first = sessions.Select(1);
    auto& session = first.window;
    bool sawConnecting = false;
    bool terminal = false;
    if (!session.Open(owner, RECT{0, 0, 640, 480}, [&](remote::RdpWindowState state, const std::wstring&) {
            if (state == remote::RdpWindowState::Connecting) sawConnecting = true;
            if (state == remote::RdpWindowState::Failed) terminal = true;
        })) return 11;
    if (multi) {
        ShowWindow(owner, SW_SHOWNOACTIVATE);
        // The new right edge must be inside both the popup clip and child
        // viewport on every step, even when no further RDP frames arrive.
        HWND surface = GetWindow(session.Window(), GW_CHILD);
        HRGN clip = CreateRectRgn(0, 0, 0, 0);
        if (!surface || !clip) return 52;
        for (int left : {224, 198, 151, 102, 67, 62, 88, 163, 224}) {
            session.SetBounds({left, 34, 640, 480}, 13.0f);
            RECT client{};
            if (!GetClientRect(surface, &client) || client.right != 640-left || client.bottom != 446 ||
                GetWindowRgn(session.Window(), clip) == ERROR ||
                !PtInRegion(clip, client.right-1, 100) ||
                PtInRegion(clip, client.right-1, client.bottom-1)) return 53;
        }
        session.SetBounds({0, 0, 640, 480});
        if (GetWindowRgn(session.Window(), clip) != ERROR) return 54;
        DeleteObject(clip);
        const auto ole = OleInitialize(nullptr);
        std::vector<char> theme(Default_ext, Default_ext + Default_ext_size);
        if (!Ex_Init(GetModuleHandleW(nullptr), ENGINE_FLAG_DPI_ENABLE, 0, 0,
                     theme.data(), theme.size(), L"Microsoft YaHei UI", 13)) return 42;
        remote::PerformanceTip tip;
        for (const auto type : {remote::DetailMode::Pipeline, remote::DetailMode::Decode, remote::DetailMode::Encoding,
                                remote::DetailMode::Frames, remote::DetailMode::Latency, remote::DetailMode::Traffic}) {
            const HWND focus = GetFocus();
            if (!tip.Open(owner, RECT{20, 6, 100, 26}, type, first.id, session, L"本地测试")) return 43;
            HWND popup = tip.Window();
            if (!popup || GetWindow(popup, GW_OWNER) != owner) return 44;
            // IsWindowVisible includes ancestors on the non-interactive desktop.
            if (!(GetWindowLongW(popup, GWL_STYLE) & WS_VISIBLE)) return 46;
            if (GetFocus() != focus) return 47;
            RECT dimensions{};
            GetClientRect(popup, &dimensions);
            const int rows = type == remote::DetailMode::Pipeline || type == remote::DetailMode::Decode ? 8 :
                             type == remote::DetailMode::Traffic ? 9 : 7;
            if (dimensions.bottom != 48 + rows * 23) return 51;
            if (GetWindowLongW(popup, GWL_EXSTYLE) & WS_EX_TRANSPARENT) return 48;
            if (!Ex_DUIFromWindow(popup)) return 49;
            for (int paint = 0; paint < 12; ++paint) {
                InvalidateRect(popup, nullptr, FALSE);
                UpdateWindow(popup);
                if (!IsWindow(popup) || GetFocus() != focus) return 50;
            }
            tip.Close(&session);
            if (IsWindow(popup) || tip.session) return 45;
        }
        Ex_UnInit();
        if (SUCCEEDED(ole)) OleUninitialize();
        ShowWindow(owner, SW_HIDE);
    }
    remote::RdpFeatureOptions features;
    features.enableNla = false;
    features.enableAudio = false;
    features.enableClipboard = false;
    if (!session.Connect(options.target, options.display, false, features)) return 12;
    bool secondConnecting = false;
    if (multi) {
        auto& second = sessions.Select(3);
        if (!second.window.Open(owner, RECT{0, 0, 640, 480}, [&](auto state, const std::wstring&) {
                if (state == remote::RdpWindowState::Connecting) secondConnecting = true;
                if (state == remote::RdpWindowState::Failed) terminal = true;
            })) return 30;
        if (!second.window.Connect(options.target, options.display, false, features)) return 31;
    }
    const ULONGLONG deadline = GetTickCount64() + 3000;
    while (GetTickCount64() < deadline) {
        MSG message{};
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        if (sawConnecting && (!multi || secondConnecting)) break;
        Sleep(10);
    }
    Sleep(300);
    if (multi) {
        if (!secondConnecting) return 32;
        const auto id = sessions.Current().id;
        const auto firstId = first.id;
        const HWND original = first.window.Window();
        if (!original || original == sessions.Current().window.Window()) return 33;
        HWND other = sessions.Current().window.Window();
        ShowWindow(owner, SW_SHOWNOACTIVATE);
        // Windows reports IsWindowVisible == FALSE even for the owner on a
        // noninteractive window station. Verify the show/hide state of each HWND
        // and check effective visibility too when the owner itself is visible.
        auto shown = [&](HWND hwnd) {
            return IsWindow(hwnd) && (GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_VISIBLE) &&
                   (!IsWindowVisible(owner) || IsWindowVisible(hwnd));
        };
        auto hidden = [](HWND hwnd) {
            return IsWindow(hwnd) && !(GetWindowLongPtrW(hwnd, GWL_STYLE) & WS_VISIBLE);
        };
        for (int i = 0; i < 20; ++i) {
            if (&sessions.Select(1) != &first) return 34;
            sessions.Current().window.SetVisible(true);
            if (!shown(original) || !hidden(other)) return 38;
            if (sessions.Select(3).id != id) return 34;
            sessions.Current().window.SetVisible(true);
            if (!shown(other) || !hidden(original)) return 39;
        }
        sessions.DeviceDeleted(0);
        if (sessions.Lookup(firstId)->device != 0 || sessions.Lookup(id)->device != 2) return 35;
        sessions.Remove(2);
        if (sessions.Lookup(id) || sessions.Current().id != firstId || first.window.Window() != original ||
            first.window.State() != remote::RdpWindowState::Connecting) return 36;
        sessions.Current().window.SetVisible(true);
        if (!shown(original) || IsWindow(other)) return 40;
        if (sessions.Select(2).id == id || sessions.Lookup(id)) return 37;
        sessions.Remove(2);
        Sleep(100);
    }
    const ULONGLONG cancelStart = GetTickCount64();
    sessions.CloseAll();
    const ULONGLONG cancelElapsed = GetTickCount64() - cancelStart;
    DestroyWindow(owner);
    if (!sawConnecting || terminal) return 20;
    if (cancelElapsed > 2000) return 21;
    return 0;
}

// Run in a separate process from the test server so its Winsock startup
// cannot accidentally initialize the client's process for it.
int main(int argc, char** argv) {
    if (argc == 2 && std::string(argv[1]) == "video-status") {
        remote::RdpSession session;
        if (!session.VideoStatus().empty()) return 1;
        if (!session.VideoStatusWithFps(0).empty()) return 10;
        session.SubmitFrame({});
        if (session.VideoStatusWithFps(12) != L"暂无视频-12 FPS") return 11;
        session.RecordDecode(remote::RdpSession::BitmapCodec, 0);
        if (session.VideoStatusWithFps(30) != L"暂无视频-30 FPS") return 12;
        session.RecordDecode(0x0003, 0);
        if (session.VideoStatusWithFps(22) != L"暂无视频-22 FPS") return 13;
        session.RecordDecode(remote::RdpSession::GfxPending, -1);
        if (session.VideoStatusWithFps(0) != L"暂无视频-0 FPS") return 14;
        session.RecordDecode(0x000f, 1);
        if (session.VideoStatus() != L"H.264-硬解") return 2;
        remote::RdpSession other;
        other.RecordDecode(0x000b, 0);
        if (other.VideoStatus() != L"H.264-软解" || session.VideoStatus() != L"H.264-硬解") return 5;
        session.RecordDecode(0x000f, 1, 15.0);
        if (session.VideoStatus() != L"H.264-硬解(15ms)") return 6;
        if (session.VideoStatusWithFps(58) != L"硬解(H.264)-58 FPS") return 15;
        for (unsigned codec : {0x000aU, remote::RdpSession::BitmapCodec, 0x0008U}) {
            session.RecordDecode(codec, 0);
            if (session.VideoStatusWithFps(0) != L"硬解(H.264)-0 FPS") return 22;
        }
        if (session.VideoStatus() != L"ClearCodec-软解") return 23;
        session.RecordDecode(0x000b, 0);
        if (session.VideoStatusWithFps(17) != L"软解(H.264)-17 FPS") return 24;
        session.RecordDecode(remote::RdpSession::GfxPending, -1);
        if (session.VideoStatusWithFps(1) != L"暂无视频-1 FPS") return 25;
        int samples = 0;
        auto count = [&](auto& d) { ++samples; ++d.gfx; };
        session.Collect(remote::DetailMode::Frames, count);
        session.SetDetails(remote::DetailMode::Latency);
        session.Collect(remote::DetailMode::Latency, [](auto& d) {
            d.rtt.Observe(8000);
            d.rtt.Observe(12000);
            d.serverAverageMs = 97;
        });
        if (session.ReadDetails().rtt.MeanMs() != 10 || session.ReadDetails().rtt.count != 2) return 16;
        session.SetDetails(remote::DetailMode::Closed);
        session.SetDetails(remote::DetailMode::Latency);
        if (session.ReadDetails().rtt.count) return 17;
        session.Collect(remote::DetailMode::Frames, count);
        session.SetDetails(remote::DetailMode::Frames);
        session.Collect(remote::DetailMode::Frames, count);
        if (session.ReadDetails().gfx != 1) return 7;
        session.SetDetails(remote::DetailMode::Closed);
        session.Collect(remote::DetailMode::Frames, count);
        if (samples != 1 || session.ReadDetails().gfx) return 8;
        session.RecordDecode(0x0010, 0);
        if (session.VideoStatus() != L"H.265-软解") return 3;
        session.RecordDecode(0x0010, 0, 0.2);
        if (session.VideoStatusWithFps(0) != L"软解(H.265)-0 FPS") return 21;
        if (session.VideoStatus() != L"H.265-软解(<1ms)") return 9;
        session.PublishCursor({{}, true});
        session.Disconnect();
        if (session.TakeCursor() || session.HasFrame() || session.TakeLatestFrame()) return 19;
        if (!session.VideoStatusWithFps(0).empty()) return 20;
        session.RecordDecode(remote::RdpSession::NoCodec, -1);
        return session.VideoStatus().empty() ? 0 : 4;
    }
    if (argc < 3 || argc > 4) return 2;
    const std::string mode = argc == 4 ? argv[3] : "transport";
    const unsigned long port = std::strtoul(argv[2], nullptr, 10);
    if (port == 0 || port > 65535) return 2;
    remote::RdpSessionOptions options;
    for (const char* ch = argv[1]; *ch; ++ch) options.target.host.push_back(*ch);
    options.target.port = static_cast<std::uint16_t>(port);
    options.target.username = L"local-transport-test";
    options.target.password = L"unused-local-test-password";
    options.enableClipboard = false;
    options.enableAudio = false;
    options.autoReconnect = false;
    if (mode == "certificate-default") options.acceptUntrustedCertificates = false;
    if (mode != "transport" && mode != "certificate-inspect") options.enableNla = false;
    if (mode == "ui-cancel-connecting" || mode == "ui-multi")
        return CheckCancelWhileConnecting(argv[1], port, mode == "ui-multi");
    if (mode.rfind("ui-", 0) == 0) return CheckWindowAdapter(options, mode);

    std::mutex mutex;
    std::condition_variable changed;
    bool finished = false;
    int certificatePrompts = 0;
    bool certificateDetailsValid = true;
    std::wstring finalMessage;
    remote::RdpSession session;
    if (!session.Connect(options, [&](remote::SessionState state, const std::wstring& message) {
            if (state == remote::SessionState::Failed || state == remote::SessionState::Connected) {
                std::lock_guard lock(mutex);
                finished = true;
                finalMessage = message;
                changed.notify_one();
            }
        }, {}, (mode == "certificate-default" || mode == "certificate-auto") ? remote::RdpSession::CertificateCallback{} :
            remote::RdpSession::CertificateCallback{[&](const remote::RdpServerCertificate& certificate) {
                ++certificatePrompts;
                certificateDetailsValid = certificateDetailsValid && !certificate.host.empty() &&
                    certificate.port == port && !certificate.subject.empty() &&
                    certificate.fingerprint.size() == 95;
                return mode == "certificate-accept";
            }})) return 2;
    {
        std::unique_lock lock(mutex);
        if (!changed.wait_for(lock, std::chrono::seconds(10), [&] { return finished; })) {
            std::fputs("Connection probe timed out\n", stderr);
            std::_Exit(2);
        }
    }
    session.Disconnect();
    if (!ProvidersAvailable()) return 17;
    if (socket(AF_INET, SOCK_STREAM, IPPROTO_TCP) != INVALID_SOCKET || WSAGetLastError() != WSANOTINITIALISED)
        return 7;
    if (mode == "certificate-default" || mode == "certificate-reject" || mode == "certificate-inspect") {
        if (finalMessage.find(L"服务器证书未获信任") == std::wstring::npos) return 3;
        if (finalMessage.find(L"0x00020008") == std::wstring::npos) return 4;
    }
    if (mode == "certificate-default" && certificatePrompts != 0) return 5;
    if (mode == "certificate-auto" && certificatePrompts != 0) return 5;
    if ((mode == "certificate-accept" || mode == "certificate-reject" || mode == "certificate-inspect") &&
        (certificatePrompts < 1 || !certificateDetailsValid)) return 6;
    return 0;
}
