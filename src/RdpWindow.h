#pragma once

#ifdef _WIN32
#include "RdpTypes.h"

#include <windows.h>

#include <functional>
#include <memory>
#include <string>

namespace remote {

enum class DetailMode;
struct SessionDetails;
enum class RdpWindowState {
    Idle,
    Connecting,
    Connected,
    Disconnected,
    Failed,
};

// FreeRDP 会话与 Win32 画面窗口的桥接。
class RdpWindowSession final {
public:
    using StateHandler = std::function<void(RdpWindowState, const std::wstring&)>;
    using NetworkHandler = std::function<void(long quality, long bandwidthKbps, long rttMs)>;

    RdpWindowSession();
    ~RdpWindowSession();

    RdpWindowSession(const RdpWindowSession&) = delete;
    RdpWindowSession& operator=(const RdpWindowSession&) = delete;

    // 在 parent 的客户区坐标 bounds 处创建承载窗口与画面子窗口。
    bool Open(HWND parent, const RECT& bounds, StateHandler handler);
    void Close();
    bool IsOpen() const;
    bool HasDesktopFrame() const;

    void SetBounds(const RECT& bounds, float cornerRadius = 0);
    void SetVisible(bool visible, bool minimized = false, bool fullscreen = false);
    bool CanOpenSharedFolder() const;
    void OpenSharedFolder();
    HWND CaptureFrame(RECT& viewport) const;

    // 远程画面尺寸超出当前可视区时，可在窗口模式顶部开启“抓手”模式拖动画面查看超出部分。
    bool FrameExceedsViewport() const;
    bool PanMode() const;
    void SetPanMode(bool enabled);
    void ResetPan();
    // 截图热键由主窗口捕获时，释放已转发到远端的修饰键，避免远端卡键。
    void ReleaseHotkeyModifiers(UINT modifiers);

    void SetNetworkHandler(NetworkHandler handler);

    bool Connect(const RdpTarget& target, const RdpDisplayOptions& display,
                 bool redirectDrives,
                 const RdpFeatureOptions& features = {}, const std::wstring& sharedFolder = {});
    void Disconnect();

    // 向远程会话请求新的桌面分辨率（需要会话已连接且远端支持动态分辨率）。
    bool ResizeDesktop(int width, int height);

    RdpWindowState State() const;
    std::wstring Status() const;
    bool HasNetworkStatus() const;
    long NetworkQuality() const;
    long NetworkBandwidthKbps() const;
    std::wstring VideoStatus(bool detailed = false) const;
    void SetDetails(DetailMode mode);
    SessionDetails ReadDetails();
    SIZE DesktopSize() const;
    long NetworkRttMs() const;
    double UploadBytesPerSecond() const;
    double DownloadBytesPerSecond() const;

    // 失败状态下解析人类可读的错误描述。
    std::wstring ResolveFailureMessage();

    HWND Window() const;

public:
    struct Impl;

private:
    std::unique_ptr<Impl> impl_;
};

} // namespace remote
#endif
