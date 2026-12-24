#include "RdpWindow.h"
#include "Screenshot.h"
#include "RdpFrameView.h"
#include "RdpMouseInput.h"
#include "RdpKeyboardInput.h"
#include "RdpSession.h"

#ifdef _WIN32

#include <algorithm>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <mutex>
#include <string>
#include <vector>

namespace remote {
namespace {
HCURSOR RingCursor() {
    struct Ring {
        HCURSOR handle = nullptr;
        Ring() {
            // Transparent center, white stroke and black edges on either background.
            BYTE mask[32][4], color[32][4]{};
            std::memset(mask, 0xff, sizeof(mask));
            for (int y = 0; y < 32; ++y) {
                for (int x = 0; x < 32; ++x) {
                    const int r2 = (x - 16)*(x - 16) + (y - 16)*(y - 16);
                    if (r2 < 36 || r2 >= 100) continue;
                    const BYTE bit = 0x80 >> (x % 8);
                    mask[y][x / 8] &= ~bit;
                    if (r2 >= 49 && r2 < 81) color[y][x / 8] |= bit;
                }
            }
            handle = CreateCursor(GetModuleHandleW(nullptr), 16, 16, 32, 32, mask, color);
        }
        ~Ring() { if (handle) DestroyCursor(handle); }
    };
    static const Ring ring;
    return ring.handle ? ring.handle : LoadCursorW(nullptr, IDC_ARROW);
}

LRESULT CALLBACK ContainerWndProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_NCHITTEST) {
        // Keep the remote view geometry intact and pass outer resize hits to its owner.
        const HWND owner = GetWindow(hWnd, GW_OWNER);
        if (owner) {
            const LRESULT ownerHit = SendMessageW(owner, WM_NCHITTEST, wParam, lParam);
            if (ownerHit == HTRIGHT || ownerHit == HTBOTTOM || ownerHit == HTBOTTOMRIGHT) return HTTRANSPARENT;
        }
        return HTCLIENT;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

// RDP 控件承载窗口是独立弹出窗口，底部两个角需裁成与承载卡片一致的圆角。
HRGN CreateDesktopRegion(int w, int h, float radius) {
    constexpr int kSteps = 24;
    constexpr float kHalfPi = 1.57079633f;
    const float r = std::min(SquircleCornerExtent(radius),
                             std::min(static_cast<float>(w), static_cast<float>(h)) * 0.5f);
    POINT pts[2 + 2 * (kSteps + 1)]{};
    int n = 0;
    pts[n++] = POINT{0, 0};
    pts[n++] = POINT{w, 0};
    for (int i = 0; i <= kSteps; ++i) {
        const float t = kHalfPi * i / kSteps;
        const float x = (w - r) + r * SquircleAxis(std::cos(t));
        const float y = (h - r) + r * SquircleAxis(std::sin(t));
        pts[n++] = POINT{static_cast<LONG>(std::lround(x)), static_cast<LONG>(std::lround(y))};
    }
    for (int i = kSteps; i >= 0; --i) {
        const float t = kHalfPi * i / kSteps;
        const float x = r - r * SquircleAxis(std::cos(t));
        const float y = (h - r) + r * SquircleAxis(std::sin(t));
        pts[n++] = POINT{static_cast<LONG>(std::lround(x)), static_cast<LONG>(std::lround(y))};
    }
    return CreatePolygonRgn(pts, n, ALTERNATE);
}

constexpr UINT16 kKbdFlagsExtended = 0x0100;
constexpr UINT16 kKbdFlagsRelease = 0x8000;

} // namespace

// ---------------------------------------------------------------------------
// Impl
// ---------------------------------------------------------------------------
struct RdpWindowSession::Impl {
    HWND container = nullptr;
    HWND owner = nullptr;
    StateHandler handler;
    NetworkHandler networkHandler;
    RdpWindowState state = RdpWindowState::Idle;
    std::wstring status;
    bool classRegistered = false;
    bool hasNetworkStatus = false;
    long networkQuality = 0;
    long networkBandwidthKbps = 0;
    long networkRttMs = 0;
    std::unique_ptr<RdpSession> nativeSession;
    HWND frameWindow = nullptr;
    float cornerRadius = 0;
    DirtyFrame lastFrame{};
    PointerStyle pointerStyle = PointerStyle::Arrow;
    RdpSession::Cursor remoteCursor;
    void ApplyPointer() const {
        if (panMode) SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
        else if (pointerStyle == PointerStyle::Ring) SetCursor(RingCursor());
        else if (pointerStyle == PointerStyle::Remote && remoteCursor.hidden) SetCursor(nullptr);
        else if (pointerStyle == PointerStyle::Remote && remoteCursor.handle)
            SetCursor(static_cast<HCURSOR>(remoteCursor.handle.get()));
        else SetCursor(LoadCursorW(nullptr, IDC_ARROW));
    }
    DisplayRate displayRate;
    std::chrono::steady_clock::time_point previousPaint{};
    struct NativeStateUpdate {
        RdpWindowState state;
        std::wstring message;
    };
    struct CertificateRequest {
        RdpServerCertificate certificate;
        std::mutex mutex;
        std::condition_variable changed;
        bool completed = false;
        bool accepted = false;
    };
    std::mutex nativeEventMutex;
    std::vector<NativeStateUpdate> nativeStates;
    std::shared_ptr<CertificateRequest> certificateRequest;
    bool nativeStopping = true;
    bool snipPressed = false;
    bool fullscreen = false;
    // 抓手（平移画面）状态：panX/panY 是当前可视区左上角在远程画面中的坐标。
    bool panMode = false;
    bool panDragging = false;
    UINT heldButtons = 0;
    // 远端当前按下的键（扫描码 | 扩展键标志 0x100），失焦或退出时补发抬起。
    std::vector<UINT> heldKeys;
    POINT lastPointer{};

    void ReleaseRemoteButtons() {
        for (const auto& button : kMouseButtons) {
            if ((heldButtons & button.mask) && nativeSession)
                nativeSession->SendMouseEvent(button.flags, static_cast<UINT16>(lastPointer.x),
                                              static_cast<UINT16>(lastPointer.y), button.xButton != 0);
        }
        heldButtons = 0;
    }

    void ReleaseRemoteKeys() {
        if (nativeSession) {
            for (UINT key : heldKeys) {
                nativeSession->SendKeyboardEvent(
                    kKbdFlagsRelease | ((key & 0x100) ? kKbdFlagsExtended : 0),
                    static_cast<std::uint8_t>(key & 0xFF));
            }
        }
        heldKeys.clear();
    }

    // 截图热键按下时，修饰键往往已经转发给远端了，先补一次抬起，避免远端残留 Ctrl/Alt/Shift/Win。
    void ReleaseModifierKeys(UINT mods) {
        const UINT bits[] = {MOD_CONTROL, MOD_CONTROL, MOD_ALT, MOD_ALT, MOD_SHIFT, MOD_SHIFT, MOD_WIN, MOD_WIN};
        const UINT keys[] = {VK_LCONTROL, VK_RCONTROL, VK_LMENU, VK_RMENU,
                             VK_LSHIFT, VK_RSHIFT, VK_LWIN, VK_RWIN};
        for (int i = 0; i < 8; ++i) {
            if (!(mods & bits[i])) continue;
            const UINT scan = MapVirtualKeyW(keys[i], MAPVK_VK_TO_VSC_EX);
            if (nativeSession) {
                nativeSession->SendKeyboardEvent(kKbdFlagsRelease | (scan > 255 ? kKbdFlagsExtended : 0),
                                                 static_cast<std::uint8_t>(scan));
            }
            const UINT encoded = (scan & 0xFF) | (scan > 255 ? 0x100 : 0);
            heldKeys.erase(std::remove(heldKeys.begin(), heldKeys.end(), encoded), heldKeys.end());
        }
    }

    POINT panDragStart{};
    int panDragOriginX = 0;
    int panDragOriginY = 0;
    int panX = 0;
    int panY = 0;

    void ClampPan() {
        if (!frameWindow) {
            panX = 0;
            panY = 0;
            return;
        }
        RECT client{};
        GetClientRect(frameWindow, &client);
        const int viewWidth = client.right - client.left;
        const int viewHeight = client.bottom - client.top;
        const int maxX = std::max(0, static_cast<int>(lastFrame.width) - viewWidth);
        const int maxY = std::max(0, static_cast<int>(lastFrame.height) - viewHeight);
        panX = panX < 0 ? 0 : (panX > maxX ? maxX : panX);
        panY = panY < 0 ? 0 : (panY > maxY ? maxY : panY);
    }

    bool FrameExceeds() const {
        if (!frameWindow || !lastFrame.pixels) return false;
        RECT client{};
        GetClientRect(frameWindow, &client);
        const int viewWidth = client.right - client.left;
        const int viewHeight = client.bottom - client.top;
        if (viewWidth <= 0 || viewHeight <= 0) return false;
        return static_cast<int>(lastFrame.width) > viewWidth || static_cast<int>(lastFrame.height) > viewHeight;
    }

    void ResetPanState() {
        panMode = false;
        panDragging = false;
        panX = 0;
        panY = 0;
        if (frameWindow && GetCapture() == frameWindow) ReleaseCapture();
    }

    void QueueNativeState(RdpWindowState newState, const std::wstring& message) {
        std::scoped_lock lock(nativeEventMutex);
        if (nativeStopping) return;
        nativeStates.push_back({newState, message});
        PostMessageW(frameWindow, WM_APP + 0x2F2, 0, 0);
    }

    bool ConfirmNativeCertificate(const RdpServerCertificate& certificate) {
        auto request = std::make_shared<CertificateRequest>();
        request->certificate = certificate;
        {
            std::scoped_lock lock(nativeEventMutex);
            if (nativeStopping) return false;
            certificateRequest = request;
            if (!PostMessageW(frameWindow, WM_APP + 0x2F3, 0, 0)) {
                certificateRequest.reset();
                return false;
            }
        }
        std::unique_lock lock(request->mutex);
        request->changed.wait(lock, [&] { return request->completed; });
        return request->accepted;
    }

    void StopNativeSession() {
        std::shared_ptr<CertificateRequest> request;
        {
            std::scoped_lock lock(nativeEventMutex);
            nativeStopping = true;
            nativeStates.clear();
            request = std::move(certificateRequest);
        }
        if (request) {
            std::scoped_lock lock(request->mutex);
            request->accepted = false;
            request->completed = true;
            request->changed.notify_one();
        }
        ReleaseRemoteButtons();
        ReleaseRemoteKeys();
        ResetPanState();
        if (remoteCursor.handle && GetCursor() == remoteCursor.handle.get())
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        remoteCursor = {};
        displayRate = {};
        previousPaint = {};
        if (nativeSession) {
            nativeSession->SetDetails(DetailMode::Closed);
            nativeSession->Disconnect();
        }
        lastFrame = {};
    }

    void ResetNetwork() {
        hasNetworkStatus = false;
        networkQuality = 0;
        networkBandwidthKbps = 0;
        networkRttMs = 0;
    }


    void SetState(RdpWindowState newState, const std::wstring& message) {
        state = newState;
        status = message;
        if (handler) handler(state, status);
    }
};

namespace {

constexpr UINT kNativeFrameMessage = WM_APP + 0x2F1;
constexpr UINT kNativeStateMessage = WM_APP + 0x2F2;
constexpr UINT kNativeCertificateMessage = WM_APP + 0x2F3;

void DisableWindowIme(HWND window) {
    if (!window) return;
    using AssociateContextFn = HIMC(WINAPI*)(HWND, HIMC);
    static AssociateContextFn associate = [] {
        HMODULE imm = LoadLibraryW(L"imm32.dll");
        return imm ? reinterpret_cast<AssociateContextFn>(GetProcAddress(imm, "ImmAssociateContext")) : nullptr;
    }();
    if (associate) associate(window, nullptr);
}

void SyncWindowLocks(RdpWindowSession::Impl* impl) {
    if (!impl->nativeSession || GetFocus() != impl->frameWindow ||
        impl->nativeSession->State() != SessionState::Connected) return;
    ReadKeyboardLocks(GetKeyState, [impl](bool caps, bool num, bool scroll, bool kana) {
        impl->nativeSession->SyncKeyboardLocks(caps, num, scroll, kana);
    });
}

// 截图热键按下时，修饰键往往已经转发给远端了，先补一次抬起，避免远端残留 Ctrl/Alt/Shift。
void ReleaseSnipModifiers(RdpWindowSession::Impl* impl, UINT mods) {
    if (impl) impl->ReleaseModifierKeys(mods);
}

LRESULT CALLBACK NativeFrameWndProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
    auto* impl = reinterpret_cast<RdpWindowSession::Impl*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (message == WM_NCCREATE) {
        const auto* create = reinterpret_cast<const CREATESTRUCTW*>(lParam);
        impl = static_cast<RdpWindowSession::Impl*>(create->lpCreateParams);
        SetWindowLongPtrW(window, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(impl));
    }
    if (!impl) return DefWindowProcW(window, message, wParam, lParam);
    if (message == WM_SETFOCUS) {
        // 远程画面获得键盘焦点时关闭本窗口的输入法上下文，按键只转发给远程会话。
        DisableWindowIme(window);
        impl->snipPressed = false;
        SyncWindowLocks(impl);
        return 0;
    }
    if (message == WM_CAPTURECHANGED || message == WM_CANCELMODE || message == WM_KILLFOCUS) {
        impl->ReleaseRemoteButtons();
        impl->panDragging = false;
        if (message != WM_CAPTURECHANGED && GetCapture() == window) ReleaseCapture();
    }
    if (message == WM_KILLFOCUS) {
        impl->ReleaseRemoteKeys();
        impl->snipPressed = false;
        return 0;
    }
    if (message == WM_NCDESTROY) {
        RemoveClipboardFormatListener(window);
    }
    if (message == WM_CLIPBOARDUPDATE && impl->nativeSession) {
        impl->nativeSession->NotifyClipboardChange();
        return 0;
    }
    if (message == WM_IME_SETCONTEXT || message == WM_IME_STARTCOMPOSITION || message == WM_IME_COMPOSITION ||
        message == WM_IME_ENDCOMPOSITION || message == WM_IME_NOTIFY || message == WM_IME_CONTROL ||
        message == WM_IME_REQUEST || message == WM_IME_CHAR) {
        // 本机输入法不应在远程画面窗口里组字或弹出候选窗。
        return 0;
    }
    if (message == kNativeStateMessage) {
        std::vector<RdpWindowSession::Impl::NativeStateUpdate> updates;
        {
            std::scoped_lock lock(impl->nativeEventMutex);
            updates.swap(impl->nativeStates);
        }
        for (const auto& update : updates) {
            impl->SetState(update.state, update.message);
            if (update.state == RdpWindowState::Connected) SyncWindowLocks(impl);
        }
        return 0;
    }
    if (message == kNativeCertificateMessage) {
        std::shared_ptr<RdpWindowSession::Impl::CertificateRequest> request;
        {
            std::scoped_lock lock(impl->nativeEventMutex);
            request = impl->certificateRequest;
        }
        if (!request) return 0;
        {
            std::scoped_lock lock(request->mutex);
            if (request->completed) return 0;
        }
        const auto& certificate = request->certificate;
        std::wstring text = certificate.changed ? L"服务器证书已发生变化。\n\n" : L"服务器证书未受信任。\n\n";
        text += L"地址  " + certificate.host + L":" + std::to_wstring(certificate.port) +
                L"\n名称  " + certificate.commonName + L"\n主体  " + certificate.subject +
                L"\n颁发者  " + certificate.issuer + L"\n\nSHA-256 指纹\n" + certificate.fingerprint;
        if (certificate.changed) text += L"\n\n原指纹\n" + certificate.previousFingerprint;
        text += L"\n\n请向服务器管理员核对指纹。是否仅在本次连接中信任此证书？";
        const bool accepted = MessageBoxW(impl->container, text.c_str(), L"确认远程服务器证书",
                                           MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2 | MB_SETFOREGROUND) == IDYES;
        {
            std::scoped_lock lock(request->mutex);
            if (!request->completed) {
                request->accepted = accepted;
                request->completed = true;
                request->changed.notify_one();
            }
        }
        return 0;
    }
    if (message == kNativeFrameMessage &&
        impl->nativeSession && impl->nativeSession->IsForeground()) {
        if (auto cursor = impl->nativeSession->TakeCursor()) {
            // Keep the currently selected handle alive until the UI thread has switched it.
            std::swap(impl->remoteCursor, *cursor);
            POINT point{};
            const HWND under = GetCursorPos(&point) ? WindowFromPoint(point) : nullptr;
            // SetCursor only repaints while the pointer is over one of our windows, and the
            // container border is part of the session view too.
            if (under == window || under == impl->container) impl->ApplyPointer();
        }
        if (auto frame = impl->nativeSession->TakeLatestFrame()) {
            RECT dirty{};
            const bool partial = DesktopDamage(impl->lastFrame, *frame, impl->panX, impl->panY, dirty);
            impl->lastFrame = std::move(*frame);
            InvalidateRect(window, partial ? &dirty : nullptr, FALSE);
            // Present immediately instead of queuing behind mouse, ExDUIR and timer messages.
            if (IsWindowVisible(window)) UpdateWindow(window);
        }
        return 0;
    }
    if (message == WM_SETCURSOR && LOWORD(lParam) == HTCLIENT) {
        impl->ApplyPointer();
        return TRUE;
    }
    if (impl->nativeSession) {
        if (impl->panMode) {
            // 抓手模式：左键拖动平移画面，不向远程发送鼠标事件；关闭后恢复正常控制。
            switch (message) {
            case WM_LBUTTONDBLCLK:
            case WM_LBUTTONDOWN: {
                const POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
                SetFocus(window);
                SetCapture(window);
                impl->panDragging = true;
                impl->panDragStart = pt;
                impl->panDragOriginX = impl->panX;
                impl->panDragOriginY = impl->panY;
                return 0;
            }
            case WM_MOUSEMOVE:
                if (impl->panDragging) {
                    const POINT pt{static_cast<short>(LOWORD(lParam)), static_cast<short>(HIWORD(lParam))};
                    impl->panX = impl->panDragOriginX - (pt.x - impl->panDragStart.x);
                    impl->panY = impl->panDragOriginY - (pt.y - impl->panDragStart.y);
                    impl->ClampPan();
                    InvalidateRect(window, nullptr, FALSE);
                }
                return 0;
            case WM_LBUTTONUP:
                if (impl->panDragging) {
                    impl->panDragging = false;
                    ReleaseCapture();
                }
                return 0;
            case WM_MOUSEHWHEEL:
            case WM_MOUSEWHEEL:
                return 0;
            default:
                if (const auto* button = MouseButtonFor(message, wParam))
                    return button->xButton ? TRUE : 0;
                break;
            }
        }
        auto mouseEvent = [&](UINT16 flags, LPARAM data, bool extended = false) {
            POINT point{static_cast<short>(LOWORD(data)), static_cast<short>(HIWORD(data))};
            point.x += impl->panX;
            point.y += impl->panY;
            POINT remotePoint{};
            if (!DesktopPointer(point, impl->lastFrame, impl->heldButtons != 0, remotePoint)) return false;
            if (!impl->nativeSession->SendMouseEvent(flags, static_cast<UINT16>(remotePoint.x),
                                                     static_cast<UINT16>(remotePoint.y), extended)) return false;
            impl->lastPointer = remotePoint;
            return true;
        };
        if (const auto* button = MouseButtonFor(message, wParam)) {
            const bool extended = button->xButton != 0;
            if (message != button->up) {
                SetFocus(window);
                if (mouseEvent(button->flags | kPtrFlagsDown, lParam, extended)) {
                    impl->heldButtons |= button->mask;
                    if (GetCapture() != window) SetCapture(window);
                }
            } else if (impl->heldButtons & button->mask) {
                if (!mouseEvent(button->flags, lParam, extended)) {
                    // The desktop can be unavailable during a resize.
                    impl->nativeSession->SendMouseEvent(button->flags, static_cast<UINT16>(impl->lastPointer.x),
                                                        static_cast<UINT16>(impl->lastPointer.y), extended);
                }
                impl->heldButtons &= ~button->mask;
                if (!impl->heldButtons && GetCapture() == window) ReleaseCapture();
            }
            return extended ? TRUE : 0;
        }
        switch (message) {
        case WM_MOUSEMOVE:
            mouseEvent(kPtrFlagsMove, lParam);
            return 0;
        case WM_MOUSEHWHEEL:
        case WM_MOUSEWHEEL: {
            POINT point{static_cast<LONG>(static_cast<short>(LOWORD(lParam))),
                        static_cast<LONG>(static_cast<short>(HIWORD(lParam)))};
            // Wheel messages may be routed to the focused frame even over the no-activate sidebar.
            const HWND hit = WindowFromPoint(point);
            if (hit && hit != window && (hit == impl->owner || GetWindow(hit, GW_OWNER) == impl->owner)) {
                PostMessageW(hit, message, wParam, lParam);
                return 0;
            }
            ScreenToClient(window, &point);
            const short delta = GET_WHEEL_DELTA_WPARAM(wParam);
            SendWheelSteps(message == WM_MOUSEHWHEEL, delta, [&](UINT16 flags) {
                mouseEvent(flags, MAKELPARAM(point.x, point.y));
            });
            return 0;
        }
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
        case WM_KEYUP:
        case WM_SYSKEYUP: {
            if (IsLockKey(wParam)) {
                // An absolute sync replaces both scan-code edges and ignores auto-repeat.
                if (FirstLockPress(message, lParam))
                    SyncWindowLocks(impl);
                return 0;
            }
            const bool down = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
            if (screenshot::enabled) {
                const UINT mods = screenshot::Modifiers();
                if (snip_scroll_key(static_cast<UINT>(wParam), mods, down)) return 0;
                if (static_cast<UINT>(wParam) == screenshot::key &&
                    (impl->snipPressed || (down && mods == screenshot::modifiers))) {
                    if (down && !impl->snipPressed) {
                        ReleaseSnipModifiers(impl, mods);
                        // RegisterHotKey still fires while the frame is focused, so only
                        // the unregistered case needs a trigger from here.
                        if (!screenshot::registered) screenshot::Trigger();
                    }
                    impl->snipPressed = down;
                    return 0;
                }
            }
            const UINT16 scanCode = static_cast<UINT16>((lParam >> 16) & 0xFF);
            UINT16 flags = down ? 0 : kKbdFlagsRelease;
            if ((lParam & (1LL << 24)) != 0) flags |= kKbdFlagsExtended;
            impl->nativeSession->SendKeyboardEvent(flags, static_cast<std::uint8_t>(scanCode));
            const UINT encoded = scanCode | ((flags & kKbdFlagsExtended) ? 0x100 : 0);
            auto it = std::find(impl->heldKeys.begin(), impl->heldKeys.end(), encoded);
            if (down) {
                if (it == impl->heldKeys.end()) impl->heldKeys.push_back(encoded);
            } else if (it != impl->heldKeys.end()) {
                impl->heldKeys.erase(it);
            }
            return 0;
        }
        }
    }
    if (message == WM_ERASEBKGND) return 1;
    if (message == WM_PAINT) {
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(window, &paint);
        RECT client{};
        GetClientRect(window, &client);
        const int width = client.right - client.left;
        const int height = client.bottom - client.top;
        if (width > 0 && height > 0) {
            impl->ClampPan();
            // The snapshot remains immutable through EndPaint. Paint only uncovered margins black.
            const auto& frame = impl->lastFrame;
            const LONG right = frame.pixels ? std::clamp<LONG>(LONG(frame.width) - impl->panX, 0, width) : 0;
            const LONG bottom = frame.pixels ? std::clamp<LONG>(LONG(frame.height) - impl->panY, 0, height) : 0;
            RECT side{right, 0, width, bottom}, below{0, bottom, width, height};
            auto black = static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH));
            if (right < width) FillRect(dc, &side, black);
            if (bottom < height) FillRect(dc, &below, black);
            using Clock = std::chrono::steady_clock;
            const bool detailed = impl->nativeSession && impl->nativeSession->DetailsMode() == DetailMode::Frames;
            const auto start = detailed ? Clock::now() : Clock::time_point{};
            if (PaintDesktopFrame(dc, frame, impl->panX, impl->panY)) {
                const auto now = GetTickCount64();
                if (impl->displayRate.Painted(frame.sequence, now) && detailed) {
                    const auto finish = Clock::now();
                    impl->nativeSession->Collect(DetailMode::Frames, [&](auto& d) {
                        d.queueMs += std::chrono::duration<double, std::milli>(start - frame.receivedAt).count();
                        d.paintMs += std::chrono::duration<double, std::milli>(finish - start).count();
                        if (impl->previousPaint != Clock::time_point{} && d.intervalCount < d.intervals.size())
                            d.intervals[d.intervalCount++] =
                                std::chrono::duration<double, std::milli>(finish - impl->previousPaint).count();
                        ++d.painted;
                        impl->previousPaint = finish;
                    });
                }
            }
        }
        EndPaint(window, &paint);
        return 0;
    }
    return DefWindowProcW(window, message, wParam, lParam);
}

bool EnsureNativeFrameClass() {
    WNDCLASSW wc{};
    wc.lpfnWndProc = NativeFrameWndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"MyRdpFreeRdpFrame";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    if (RegisterClassW(&wc) || GetLastError() == ERROR_CLASS_ALREADY_EXISTS) return true;
    return false;
}

} // namespace

RdpWindowSession::RdpWindowSession() : impl_(new Impl()) {}

RdpWindowSession::~RdpWindowSession() {
    Close();
}

bool RdpWindowSession::Open(HWND parent, const RECT& bounds, StateHandler handler) {
    Close();
    impl_->handler = std::move(handler);


    if (!impl_->classRegistered) {
        WNDCLASSW wc{};
        wc.lpfnWndProc = ContainerWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"MyRdpContainer";
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
            impl_->status = L"无法注册会话承载窗口";
            return false;
        }
        impl_->classRegistered = true;
    }

    const int width = bounds.right - bounds.left;
    const int height = bounds.bottom - bounds.top;
    POINT origin{0, 0};
    ClientToScreen(parent, &origin);
    impl_->owner = parent;
    // 主窗口为分层窗口（用于抗锯齿圆角与启动动画），其子窗口不会被 UpdateLayeredWindow
    // 合成，因此 RDP 控件放在由主窗口拥有的顶层弹出窗口中，并随主窗口同步位置。
    impl_->container = CreateWindowExW(WS_EX_TOOLWINDOW, L"MyRdpContainer", L"",
                                       WS_POPUP | WS_CLIPCHILDREN | WS_CLIPSIBLINGS,
                                       origin.x + bounds.left, origin.y + bounds.top, width, height,
                                       parent, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (!impl_->container) {
        impl_->status = L"无法创建会话承载窗口";
        return false;
    }

    if (!EnsureNativeFrameClass()) {
        impl_->status = L"无法注册远程画面窗口";
        DestroyWindow(impl_->container);
        impl_->container = nullptr;
        return false;
    }
    impl_->nativeSession = std::make_unique<RdpSession>();
    impl_->frameWindow = CreateWindowExW(0, L"MyRdpFreeRdpFrame", L"", WS_CHILD | WS_VISIBLE,
                                         0, 0, width, height, impl_->container, nullptr,
                                         GetModuleHandleW(nullptr), impl_.get());
    if (!impl_->frameWindow) {
        impl_->nativeSession.reset();
        impl_->status = L"无法创建远程画面窗口";
        DestroyWindow(impl_->container);
        impl_->container = nullptr;
        return false;
    }
    DisableWindowIme(impl_->frameWindow);
    AddClipboardFormatListener(impl_->frameWindow); // Polling remains a fallback.
    impl_->state = RdpWindowState::Idle;
    impl_->status.clear();
    impl_->nativeSession->SetForeground(false);
    return true;
}

void RdpWindowSession::Close() {
    if (!impl_) return;
    impl_->StopNativeSession();
    impl_->snipPressed = false;
    if (impl_->frameWindow) {
        DestroyWindow(impl_->frameWindow);
        impl_->frameWindow = nullptr;
    }
    impl_->nativeSession.reset();
    impl_->cornerRadius = 0;
    impl_->ResetPanState();
    if (impl_->container) {
        DestroyWindow(impl_->container);
        impl_->container = nullptr;
    }
    impl_->owner = nullptr;
    impl_->state = RdpWindowState::Idle;
    impl_->handler = nullptr;
    impl_->networkHandler = nullptr;
    impl_->ResetNetwork();
}

void RdpWindowSession::SetNetworkHandler(NetworkHandler handler) {
    if (impl_) impl_->networkHandler = std::move(handler);
}

bool RdpWindowSession::IsOpen() const {
    return impl_ && impl_->nativeSession;
}

void RdpWindowSession::SetBounds(const RECT& bounds, float cornerRadius) {
    if (!impl_ || !impl_->container || !impl_->frameWindow) return;
    const HWND popup = impl_->container;
    POINT origin{bounds.left, bounds.top};
    if (impl_->owner) ClientToScreen(impl_->owner, &origin);
    const int width = bounds.right - bounds.left, height = bounds.bottom - bounds.top;
    RECT previous{};
    if (width <= 0 || height <= 0 || !GetWindowRect(popup, &previous)) return;
    const bool resized = width != previous.right - previous.left || height != previous.bottom - previous.top;
    const bool moved = origin.x != previous.left || origin.y != previous.top;
    constexpr UINT flags = SWP_NOZORDER | SWP_NOACTIVATE;
    if (!resized && impl_->cornerRadius == cornerRadius) {
        if (moved) SetWindowPos(popup, nullptr, origin.x, origin.y, 0, 0, flags | SWP_NOSIZE);
        return;
    }

    // During sidebar animation the popup moves left as it grows. Painting
    // against the previous region clips each new strip on the right.
    constexpr UINT deferPaint = flags | SWP_NOREDRAW | SWP_NOCOPYBITS;
    if (!SetWindowPos(popup, nullptr, origin.x, origin.y, width, height, deferPaint)) return;
    if (resized) {
        SetWindowPos(impl_->frameWindow, nullptr, 0, 0, width, height, deferPaint);
        impl_->ClampPan();
    }
    HRGN shape = cornerRadius > 0 ? CreateDesktopRegion(width, height, cornerRadius) : nullptr;
    if (SetWindowRgn(popup, shape, FALSE)) {
        impl_->cornerRadius = shape ? cornerRadius : 0;
    } else {
        if (shape) DeleteObject(shape);
        SetWindowRgn(popup, nullptr, FALSE);
        impl_->cornerRadius = 0;
    }
    // Use the retained snapshot even when the remote desktop is completely idle.
    RedrawWindow(impl_->frameWindow, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
}

bool RdpWindowSession::FrameExceedsViewport() const {
    return impl_ && impl_->FrameExceeds();
}

bool RdpWindowSession::PanMode() const {
    return impl_ && impl_->panMode;
}

void RdpWindowSession::SetPanMode(bool enabled) {
    if (!impl_) return;
    if (enabled && !impl_->panMode) {
        impl_->ReleaseRemoteButtons();
        if (impl_->frameWindow && GetCapture() == impl_->frameWindow) ReleaseCapture();
    }
    impl_->panMode = enabled;
    if (!enabled && impl_->panDragging) {
        impl_->panDragging = false;
        if (impl_->frameWindow && GetCapture() == impl_->frameWindow) ReleaseCapture();
    }
    // 恢复控制时画面停留在当前平移位置，重新进入抓手模式可继续拖动。
    if (impl_->frameWindow) InvalidateRect(impl_->frameWindow, nullptr, FALSE);
}

void RdpWindowSession::ResetPan() {
    if (!impl_) return;
    impl_->ResetPanState();
    if (impl_->frameWindow) InvalidateRect(impl_->frameWindow, nullptr, FALSE);
}

bool RdpWindowSession::HasDesktopFrame() const {
    return impl_ && impl_->nativeSession && impl_->nativeSession->HasFrame();
}

HWND RdpWindowSession::CaptureFrame(RECT& viewport) const {
    // The owner can still have focus just after clicking the fullscreen button.
    // Actual occlusion is checked against the top-level windows during hit testing.
    if (!impl_ || !impl_->lastFrame.pixels ||
        !IsWindowVisible(impl_->frameWindow) || !GetWindowRect(impl_->frameWindow, &viewport)) return nullptr;
    viewport.right = std::min<LONG>(viewport.right, viewport.left + LONG(impl_->lastFrame.width) - impl_->panX);
    viewport.bottom = std::min<LONG>(viewport.bottom, viewport.top + LONG(impl_->lastFrame.height) - impl_->panY);
    return IsRectEmpty(&viewport) ? nullptr : impl_->container;
}

void RdpWindowSession::SetVisible(bool visible, bool minimized, bool fullscreen) {
    if (!impl_ || !impl_->container) return;
    impl_->fullscreen = visible && fullscreen;
    const bool changed = impl_->nativeSession && impl_->nativeSession->IsForeground() != visible;
    if (changed && !visible) {
        impl_->ReleaseRemoteButtons();
        impl_->ReleaseRemoteKeys();
    }
    if (impl_->nativeSession) impl_->nativeSession->SetForeground(visible, minimized);
    if (changed) {
        impl_->displayRate = {};
        impl_->displayRate.last = impl_->lastFrame.sequence;
        if (visible) {
            SyncWindowLocks(impl_.get());
            // A frame may have been queued while hidden without a UI notification.
            SendMessageW(impl_->frameWindow, kNativeFrameMessage, 0, 0);
            InvalidateRect(impl_->frameWindow, nullptr, FALSE);
        } else {
            if (GetCapture() == impl_->frameWindow) ReleaseCapture();
            impl_->snipPressed = false;
            // Retain the last snapshot for desktops with no further updates.
        }
    }
    if (changed || !!IsWindowVisible(impl_->container) != visible)
        ShowWindow(impl_->container, visible ? SW_SHOW : SW_HIDE);
}

bool RdpWindowSession::Connect(const RdpTarget& target, const RdpDisplayOptions& display,
                           bool redirectDrives,
                           const RdpFeatureOptions& features, const std::wstring& sharedFolder) {
    if (!impl_ || !impl_->nativeSession) return false;
    impl_->StopNativeSession();
    {
        std::scoped_lock lock(impl_->nativeEventMutex);
        impl_->nativeStopping = false;
    }
    RdpSessionOptions options;
    options.target = target;
    options.preferences = features.preferences;
    impl_->pointerStyle = features.preferences.pointer;
    options.acceptUntrustedCertificates = features.preferences.certificate == CertificatePolicy::Caller;
    options.display = display;
    options.enableNla = features.enableNla;
    options.qoeFeedback = features.qoeFeedback;
    options.pauseBackground = features.pauseBackground;
    options.preferUdp = features.transportMode == 1;
    options.graphicsMode = features.graphicsMode;
    options.authMode = features.authMode;
    options.restrictedAdminHash = features.restrictedAdminHash;
    options.promptCredentials = features.promptCredentials;
    options.enableClipboard = features.enableClipboard;
    options.enableAudio = features.enableAudio;
    options.enableMicrophone = features.enableMicrophone;
    options.usbIds = features.usbIds;
    options.serialPorts = features.serialPorts;
    options.enableDriveRedirection = redirectDrives;
    options.sharedFolder = sharedFolder;
    impl_->ResetNetwork();
    RdpSession::CertificateCallback verify;
    if (features.preferences.certificate == CertificatePolicy::Confirm)
        verify = [impl = impl_.get()](const RdpServerCertificate& cert) { return impl->ConfirmNativeCertificate(cert); };
    const bool started = impl_->nativeSession->Connect(
        std::move(options),
        [impl = impl_.get()](SessionState state, const std::wstring& message) {
            if (!impl) return;
            RdpWindowState mapped = RdpWindowState::Failed;
            switch (state) {
            case SessionState::Connecting: mapped = RdpWindowState::Connecting; break;
            case SessionState::Connected: mapped = RdpWindowState::Connected; break;
            case SessionState::Disconnected: mapped = RdpWindowState::Disconnected; break;
            case SessionState::Reconnecting: mapped = RdpWindowState::Connecting; break;
            case SessionState::Failed: mapped = RdpWindowState::Failed; break;
            }
            impl->QueueNativeState(mapped, message);
        },
        [frameWindow = impl_->frameWindow]() {
            PostMessageW(frameWindow, kNativeFrameMessage, 0, 0);
        }, std::move(verify));
    if (started) {
        impl_->state = RdpWindowState::Connecting;
        impl_->status = L"正在连接远程桌面";
    } else if (impl_->status.empty()) impl_->status = L"无法启动远程桌面连接";
    return started;
}

bool RdpWindowSession::CanOpenSharedFolder() const {
    return impl_ && impl_->nativeSession && impl_->state == RdpWindowState::Connected &&
           impl_->nativeSession->CanOpenSharedFolder();
}

void RdpWindowSession::OpenSharedFolder() {
    if (CanOpenSharedFolder()) impl_->nativeSession->OpenSharedFolder();
}

void RdpWindowSession::Disconnect() {
    if (!impl_) return;
    if (impl_->nativeSession) {
        impl_->StopNativeSession();
        impl_->SetState(RdpWindowState::Disconnected, L"远程桌面连接已断开");
        return;
    }
}

bool RdpWindowSession::ResizeDesktop(int width, int height) {
    if (!impl_ || !impl_->nativeSession || width < 640 || height < 360) return false;
    // Dynamic resize is unavailable. Preserve the active profile and its frame limit.
    return false;
}

void RdpWindowSession::ReleaseHotkeyModifiers(UINT modifiers) {
    if (impl_) impl_->ReleaseModifierKeys(modifiers);
}

RdpWindowState RdpWindowSession::State() const {
    return impl_ ? impl_->state : RdpWindowState::Idle;
}

std::wstring RdpWindowSession::Status() const {
    return impl_ ? impl_->status : std::wstring();
}

bool RdpWindowSession::HasNetworkStatus() const {
    if (impl_ && impl_->nativeSession) return impl_->state == RdpWindowState::Connected && impl_->nativeSession->NetworkStatus().available;
    return impl_ && impl_->hasNetworkStatus;
}

long RdpWindowSession::NetworkQuality() const {
    return impl_ ? impl_->networkQuality : 0;
}

long RdpWindowSession::NetworkBandwidthKbps() const {
    if (impl_ && impl_->nativeSession) return impl_->nativeSession->NetworkStatus().bandwidthKbps;
    return impl_ ? impl_->networkBandwidthKbps : 0;
}

std::wstring RdpWindowSession::VideoStatus(bool detailed) const {
    if (!impl_ || !impl_->nativeSession) return {};
    if (detailed) return impl_->nativeSession->VideoStatus();
    return impl_->nativeSession->VideoStatusWithFps(impl_->displayRate.Fps(GetTickCount64()));
}

void RdpWindowSession::SetDetails(DetailMode mode) {
    if (!impl_ || !impl_->nativeSession) return;
    impl_->previousPaint = {};
    impl_->nativeSession->SetDetails(mode);
}

SessionDetails RdpWindowSession::ReadDetails() {
    return impl_ && impl_->nativeSession ? impl_->nativeSession->ReadDetails() : SessionDetails{};
}

SIZE RdpWindowSession::DesktopSize() const {
    if (!impl_) return {};
    return {static_cast<LONG>(impl_->lastFrame.width), static_cast<LONG>(impl_->lastFrame.height)};
}

long RdpWindowSession::NetworkRttMs() const {
    if (impl_ && impl_->nativeSession) {
        const auto sample = impl_->nativeSession->NetworkStatus();
        return sample.rttAvailable ? sample.rttMs : -1;
    }
    return impl_ ? impl_->networkRttMs : 0;
}

double RdpWindowSession::UploadBytesPerSecond() const {
    if (impl_ && impl_->nativeSession) return impl_->nativeSession->NetworkStatus().uploadBytesPerSecond;
    return 0;
}

double RdpWindowSession::DownloadBytesPerSecond() const {
    if (impl_ && impl_->nativeSession) return impl_->nativeSession->NetworkStatus().downloadBytesPerSecond;
    return 0;
}

std::wstring RdpWindowSession::ResolveFailureMessage() {
    return impl_ && !impl_->status.empty() ? impl_->status : L"连接失败";
}

HWND RdpWindowSession::Window() const {
    return impl_ ? impl_->container : nullptr;
}

} // namespace remote

#endif
