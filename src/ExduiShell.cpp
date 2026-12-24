#include "ExduiShell.h"
#include "AppVersion.h"
#include "Screenshot.h"
#include "snip.h"

#ifdef _WIN32

#include <cstdint>

#include "ExDUIR_Func.h"
#include <d2d1_1.h>

#include "EmbeddedAssets.h"
#include "DeviceText.h"
#include "TextEncoding.h"
#include "WinFile.h"
#include "UsbPicker.h"
#include "RdpWindow.h"
#include "PerformanceTip.h"
#include "SessionList.h"
#include "RdpDisplayProfiles.h"
#include "RdpFeatureOverride.h"
#include "RdpTypes.h"
#include "RdpFrameView.h"

#include <shlobj.h>
#include <imm.h>
#include <wincrypt.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <functional>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace remote {
namespace {

// ---------------------------------------------------------------------------
// 尺寸与配色
// ---------------------------------------------------------------------------
constexpr int kWindowWidth = 1120;
constexpr int kWindowHeight = 760;
constexpr int kMinWindowWidth = 920;
constexpr int kMinWindowHeight = 680;
constexpr int kSidebarWidth = 224;
constexpr int kSidebarCollapsedWidth = 62;

constexpr int kContentRight = 40;
constexpr int kTitleTop = 10;
constexpr int kHeaderDividerY = 56;
constexpr int kCardTop = 74;
constexpr int kBottomMargin = 24;

constexpr int kDragStripHeight = 52;
constexpr int kWindowRadius = 20;

constexpr wchar_t kAppVersion[] = MYRDP_VERSION_WSTR;
constexpr int kBodySize = 14;
constexpr int kCaptionSize = 12;
constexpr wchar_t kFontFamily[] = L"Microsoft YaHei UI";

// ExARGB 参数顺序为 (r, g, b, a)
const EXARGB kPrimary        = ExARGB(37, 99, 235, 255);
const EXARGB kPrimaryHover   = ExARGB(59, 116, 240, 255);
const EXARGB kPrimaryPressed = ExARGB(29, 78, 216, 255);
const EXARGB kPrimarySoft    = ExARGB(234, 242, 255, 255);
const EXARGB kTextTitle      = ExARGB(15, 23, 42, 255);
const EXARGB kTextBody       = ExARGB(51, 65, 85, 255);
const EXARGB kTextMuted      = ExARGB(100, 116, 139, 255);
const EXARGB kTextFaint      = ExARGB(112, 128, 149, 255);
// 禁用态控件配色（灰底灰字、不可点击，控件保留原位不隐藏）
const EXARGB kDisabledBg     = ExARGB(238, 240, 244, 255);
const EXARGB kDisabledOnBg   = ExARGB(226, 230, 238, 255);
const EXARGB kDisabledBorder = ExARGB(214, 220, 230, 255);
const EXARGB kDisabledText   = ExARGB(138, 148, 163, 255);
const EXARGB kDisabledOnText = ExARGB(102, 114, 132, 255);
const EXARGB kWhite          = ExARGB(255, 255, 255, 255);
const EXARGB kPageBg         = ExARGB(236, 239, 245, 255);
const EXARGB kSidebarBg      = ExARGB(225, 232, 244, 255);
const EXARGB kSidebarBorder  = ExARGB(203, 214, 232, 255);
const EXARGB kCardBorder     = ExARGB(222, 230, 242, 255);
const EXARGB kSectionBg      = ExARGB(245, 248, 253, 255);
const EXARGB kSectionBorder  = ExARGB(226, 233, 245, 255);
const EXARGB kDivider        = ExARGB(233, 238, 246, 255);
const EXARGB kInputBorder    = ExARGB(196, 207, 224, 255);
const EXARGB kInputBorderStrong = ExARGB(184, 197, 216, 255);
const EXARGB kInputTint      = ExARGB(255, 252, 247, 255);
const EXARGB kRowBg          = ExARGB(248, 250, 252, 255);
const EXARGB kRowHover       = ExARGB(241, 246, 254, 255);
const EXARGB kGhostHover     = ExARGB(241, 245, 249, 255);
const EXARGB kSuccess        = ExARGB(22, 163, 74, 255);
const EXARGB kAmber          = ExARGB(217, 119, 6, 255);
const EXARGB kDanger         = ExARGB(220, 38, 38, 255);
const EXARGB kDangerSoft     = ExARGB(254, 226, 226, 255);
const EXARGB kToggleOff      = ExARGB(203, 213, 225, 255);
const EXARGB kNeutralSoft    = ExARGB(238, 242, 247, 255);

constexpr UINT kMsgRefresh = WM_APP + 1;
constexpr UINT kMsgSession = WM_APP + 2;
constexpr UINT kMsgOverlayZOrder = WM_APP + 3;
constexpr UINT kEditSetPasswordMode = WM_APP + 77;
constexpr UINT kMsgAsyncDone = WM_APP + 5;
constexpr UINT_PTR kTimerId = 0x4D52;
constexpr UINT_PTR kResizeTimerId = 0x4D53;
constexpr UINT_PTR kBootTimerId = 0x4D54;
constexpr UINT_PTR kSidebarAnimTimerId = 0x4D55;
constexpr UINT_PTR kFormSaveTimerId = 0x4D56;
constexpr UINT_PTR kFormPickerTimerId = 0x4D57;
constexpr UINT_PTR kSidebarOpenTimerId = 0x4D58;
constexpr UINT_PTR kSidebarFadeTimerId = 0x4D59;
constexpr ULONGLONG kSidebarLeaveDelayMs = 80;
constexpr ULONGLONG kSidebarFadeMs = 220;
constexpr UINT kSidebarOpenDelayMs = 300;
constexpr UINT kFormPickerIntervalMs = 16;
constexpr int kFormPickerAnimDurationMs = 144;
constexpr int kSidebarAnimDuration = 224;
constexpr UINT kSidebarAnimIntervalMs = 16;
// 仅在短暂的启动过渡中提高刷新频率。整窗快照按原尺寸淡入。
constexpr UINT kBootAnimIntervalMs = 16;
constexpr UINT kSplashHoldMs = 70;
constexpr double kBootDurationMs = 320.0;

// ---------------------------------------------------------------------------
// 页面与交互模型
// ---------------------------------------------------------------------------
enum class Page { Remote, Form, Session, Settings, About };

enum class HotAction : int {
    None = 0,
    NavRemote, NavSettings, NavAbout,
    AddDevice, CloseWindow, MinimizeWindow, MaximizeWindow, SidebarToggle,
    DeviceConnect, DeviceEdit, DeviceDelete, DeviceSidebar, DeviceSidebarDelete,
    SessionBanner, SessionDisconnect, SessionRetry, SessionFullscreen, SessionPan, SessionFolder,
    FormQuality, FormIcon, FormColor, FormIconToggle, FormColorToggle,
    FormToggleFeature, FormPickUsb, FormToggleDrives, FormToggleAdaptive, FormFixedResolution,
    FormCustomDepth, FormCustomWallpaper, FormCustomFontSmoothing, FormCustomAnimations, FormPasswordToggle,
    VideoDetails, ToggleQoe, ToggleBackground, FormCustomFps, ToggleAutoStart, BrowseSharedFolder, ClearSharedFolder,
    SettingsTab, ToggleScreenshot, ToggleSnipPicker, RecordScreenshot, ToggleSnipGroup, ToggleSnipButton, SetSecurity, SetKeepAlive, SetPointerStyle,
    SetAuthMode, SetTransport, SetGraphics, SetDecoder, SetVideoCodec,
    PickerItem, PickerPage, PickerRefresh, PickerUp, PickerApply, PickerCancel,
    ModalBackdrop, ConfirmCancel, ConfirmDisconnect,
};

struct Hotspot {
    RECT rc;
    HotAction action;
    int index;
    DetailMode detail = DetailMode::Closed;
};

struct ConnectionRecord {
    std::wstring name;
    std::wstring host;
    std::wstring port = L"3389";
    std::wstring username;
    std::wstring password;
    // 保留原始 DPAPI 密文，解密失败时下次保存不会把密码覆盖成空串。
    std::wstring passwordCipher;
    std::wstring restrictedAdminHashCipher;
    std::wstring domain;
    std::wstring description;
    int quality = 1;
    int authMode = 0;  // 0 普通密码/凭据 1 空密码账户 2 Restricted Admin
    int credentialStorage = 0;  // 0 保存到本地 1 每次连接输入
    bool blankPasswordConfirmed = false;
    std::wstring restrictedAdminHash;
    bool enableNla = true;
    int transportMode = 0;  // 0 仅 TCP 1 自动尝试 UDP
    int graphicsMode = 0;   // 0 自动 1 RemoteFX 2 兼容 3 GFX
    int colorDepth = 0;     // 旧版单设备色彩深度覆盖，保留用于兼容
    int audioOverride = -1;        // -1 跟随全局，0 关，1 开
    int micOverride = -1;
    int clipboardOverride = -1;
    int diagnosticsOverride = 1; // 保留旧设备记录的第 26 号字段
    int customColorDepth = 24;    // 自定义画质：16/24/32
    bool customWallpaper = true;
    bool customFontSmoothing = true;
    bool customAnimations = true;
    int customFps = 30;
    UsbSelection usb;
    bool redirectDrives = false;
    bool redirectPrinters = false;
    bool adaptiveResolution = true;
    int fixedResolution = 5;
    std::wstring icon = L"remote";
    int iconColor = 0;
};

struct ResolutionOption {
    int width;
    int height;
    const wchar_t* label;
};

const ResolutionOption kResolutions[] = {
    {1280, 720, L"1280×720"},   {1280, 800, L"1280×800"},
    {1366, 768, L"1366×768"},   {1440, 900, L"1440×900"},
    {1600, 900, L"1600×900"},   {1920, 1080, L"1920×1080"},
    {1920, 1200, L"1920×1200"}, {2560, 1440, L"2560×1440"}, {0, 0, L"适应窗口"},
};
constexpr int kResolutionCount = static_cast<int>(sizeof(kResolutions) / sizeof(kResolutions[0]));

int ClampResolutionIndex(int index) { return (index >= 0 && index < kResolutionCount) ? index : 5; }
constexpr int kAuthCount = 3;

int ClampAuthMode(int mode) { return (mode >= 0 && mode < kAuthCount) ? mode : 0; }
int ClampCredStorage(int mode) { return mode == 1 ? 1 : 0; }
int ClampTransport(int mode) { return mode == 1 ? 1 : 0; }
int ClampGraphicsMode(int mode) { return (mode >= 0 && mode <= 3) ? mode : 0; }
constexpr int kGraphicsOrder[] = {0, 3, 1, 2}; // Keep stored mode numbers stable.
constexpr int kKeepAliveIdle[] = {10, 30, 60, 120, -1};
int ClampColorDepthChoice(int depth) { return depth == 16 ? 16 : (depth == 24 ? 24 : (depth == 32 ? 32 : 0)); }

struct DeviceIconOption {
    const wchar_t* key;
    const wchar_t* label;
};

const DeviceIconOption kDeviceIcons[] = {
    {L"remote", L"桌面"},
    {L"server", L"服务器"},
    {L"laptop", L"笔记本"},
    {L"database", L"数据库"},
    {L"cloud", L"云端"},
};
constexpr int kDeviceIconCount = static_cast<int>(sizeof(kDeviceIcons) / sizeof(kDeviceIcons[0]));

struct DeviceColorOption {
    EXARGB main;
    EXARGB soft;
    const wchar_t* label;
};

const DeviceColorOption kDeviceColors[] = {
    {ExARGB(37, 99, 235, 255), ExARGB(211, 228, 254, 255), L"蓝色"},
    {ExARGB(22, 163, 74, 255), ExARGB(220, 252, 231, 255), L"绿色"},
    {ExARGB(234, 88, 12, 255), ExARGB(255, 237, 213, 255), L"橙色"},
    {ExARGB(220, 38, 38, 255), ExARGB(254, 226, 226, 255), L"红色"},
    {ExARGB(124, 58, 237, 255), ExARGB(224, 216, 254, 255), L"紫色"},
    {ExARGB(8, 145, 178, 255), ExARGB(207, 250, 254, 255), L"青色"},
};
constexpr int kDeviceColorCount = static_cast<int>(sizeof(kDeviceColors) / sizeof(kDeviceColors[0]));

const wchar_t* NormalizeDeviceIcon(const std::wstring& key) {
    for (const auto& option : kDeviceIcons) {
        if (key == option.key) return option.key;
    }
    return kDeviceIcons[0].key;
}

int ClampDeviceColor(int index) { return (index >= 0 && index < kDeviceColorCount) ? index : 0; }

// 0 省流量 1 平衡 2 清晰 3 自定义
int ClampQuality(int quality) { return quality == 0 ? 0 : (quality == 2 ? 2 : (quality == 3 ? 3 : 1)); }
int ClampDepth(int depth) { return depth == 16 ? 16 : (depth == 32 ? 32 : 24); }

int DepthIndex(int depth) { return depth == 16 ? 0 : (depth == 32 ? 2 : 1); }

enum FieldKind {
    kFieldName = 0,
    kFieldHost,
    kFieldUser,
    kFieldPassword,
    kFieldHash,
    kFieldDesc,
    kFieldCount
};

struct NavItem {
    Page page;
    const wchar_t* label;
    const wchar_t* icon;
    RECT rect;
};

// ---------------------------------------------------------------------------
// 运行时状态
// ---------------------------------------------------------------------------
Page g_page = Page::Remote;
int g_hoverIndex = 0;
HotAction g_hoverAction = HotAction::None;
int g_pressedIndex = 0;
HotAction g_pressedAction = HotAction::None;
int g_formFocus = -1;

bool g_autoStart = false;
bool g_sidebarCollapsed = false;
bool g_sidebarAnimating = false;
double g_sidebarDurationMs = kSidebarAnimDuration;
int g_sidebarAnimWidth = kSidebarWidth;
int g_sidebarAnimFrom = kSidebarWidth;
int g_sidebarAnimTo = kSidebarWidth;
ULONGLONG g_sidebarAnimStartTick = 0;

// 全局远程功能
bool g_enableAudio = true;
bool g_enableMic = false;
bool g_enableClipboard = true;

// 启动动画状态
bool g_splashActive = false;
bool g_bootAnimating = false;
ULONGLONG g_bootStartTick = 0;
HEXCANVAS g_bootLogoCanvas = 0;
HEXCANVAS g_bootCanvas = 0;
int g_bootCanvasW = 0;
int g_bootCanvasH = 0;
float g_bootExpansion = 0.0f;
int g_bootUiAlpha = 0;
int g_bootLogoAlpha = 255;
constexpr int kSplashLogoSize = 82;
bool g_cornerMaskWanted = true;

// 全局登录与连接设置
int g_authMode = 0;       // 0 普通密码/凭据 1 空密码账户 2 Restricted Admin
int g_settingsTab = 0;
int g_security = 0;       // 0 NLA or TLS, 1 require NLA, 2 TLS only
int g_keepAlive = 0;
int g_pointerStyle = 0;
int g_transportMode = 0;  // 0 仅 TCP 1 自动尝试 UDP
bool g_qoeFeedback = false;
bool g_pauseBackground = true;
int g_legacyFps = 30; // Migrate older devices without a per-device limit.
bool g_hardwareDecode = false;
bool g_preferHevc = false;
int g_videoCodecMode = 0; // 0 无损 RGB（默认） 1 H.264 2 优先 H.265
int g_graphicsMode = 0;   // 0 自动 1 RemoteFX 2 兼容 3 GFX
std::wstring g_sharedFolder;  // 全局共享文件夹（设备配置中的文件共享开关决定是否启用）

// 自定义画质（连接选择「自定义」档位时生效）
int g_customDepth = 24;
bool g_customWallpaper = true;
bool g_customFontSmoothing = true;
bool g_customAnimations = true;

std::vector<ConnectionRecord> g_devices;
std::vector<Hotspot> g_hotspots;
std::vector<Hotspot> g_overlayHotspots;
bool g_overlayPainting = false;
bool g_sidebarAutoCollapsed = false;
bool g_fullscreenSidebarVisible = false;
bool g_fullscreenSidebarExpanded = false;
// 全屏浮出栏先“待命”：刚连接/刚进入全屏时鼠标若恰好在左侧，不立刻弹出；
// 需先离开左侧热区，再在左边缘短暂停留才显示。
bool g_fullscreenSidebarArmed = false;
ULONGLONG g_fullscreenEdgeDwellSince = 0;
ULONGLONG g_sidebarLeaveTick = 0;
float g_sidebarFade = 0.0f;
bool g_collapseOnFirstFrame = false;

HWND g_mainWindow = nullptr;
HEXDUI g_exDui = 0;
HWND g_overlayWindow = nullptr;
HEXDUI g_overlayDui = 0;

// 会话状态
SessionList<RdpWindowSession> g_sessions;
int g_sidebarFirst = 0;
int g_remoteFirst = 0;
int g_sidebarCapacity = 1;
int g_remoteCapacity = 1;
auto& Current() { return g_sessions.Current(); }

bool IsLive(const SessionList<RdpWindowSession>::Entry& entry) {
    const auto state = entry.window.State();
    return entry.starting || state == RdpWindowState::Connecting || state == RdpWindowState::Connected;
}

bool DeviceIsActive(int index) {
    const auto* entry = g_sessions.Find(index);
    return entry && IsLive(*entry);
}

bool AnyConnected() {
    for (const auto& entry : g_sessions.Entries())
        if (entry.window.State() == RdpWindowState::Connected) return true;
    return false;
}

double TotalRate(bool upload) {
    double total = 0;
    for (const auto& entry : g_sessions.Entries()) {
        if (entry.window.State() == RdpWindowState::Connected)
            total += upload ? entry.window.UploadBytesPerSecond() : entry.window.DownloadBytesPerSecond();
    }
    return total;
}

int g_dotsPhase = 0;
int g_lastSentWidth = 0;
int g_lastSentHeight = 0;
bool g_resizePending = false;
bool g_sessionFullscreen = false;
bool g_restoreWasZoomed = false;
RECT g_restoreWindowRect{};
SIZE g_lastNormalWindowSize{kWindowWidth, kWindowHeight};

// 表单编辑框
int g_editIndex = -1;  // 当前配置的 g_devices 下标
HEXOBJ g_edits[kFieldCount] = {};
std::wstring g_lastValidText[kFieldCount];
bool g_restoringEdit = false;
std::wstring g_formError;
bool g_formDirty = false;
bool g_formPasswordVisible = false;
struct FormState {
    int quality = 1;
    int audioOverride = -1;
    int micOverride = -1;
    int clipboardOverride = -1;
    int customDepth = 24;
    bool customWallpaper = true;
    bool customFontSmoothing = true;
    bool customAnimations = true;
    int customFps = 30;
    UsbSelection usb;
    bool drives = false;
    bool adaptive = true;
    int fixedResolution = 5;
    std::wstring icon = L"remote";
    int iconColor = 0;

    void Load(const ConnectionRecord& record) {
        quality = ClampQuality(record.quality);
        audioOverride = ClampOverride(record.audioOverride);
        micOverride = ClampOverride(record.micOverride);
        clipboardOverride = ClampOverride(record.clipboardOverride);
        customDepth = ClampDepth(record.customColorDepth);
        customWallpaper = record.customWallpaper;
        customFontSmoothing = record.customFontSmoothing;
        customAnimations = record.customAnimations;
        customFps = record.customFps;
        usb = record.usb;
        drives = record.redirectDrives;
        adaptive = record.adaptiveResolution;
        fixedResolution = ClampResolutionIndex(record.fixedResolution);
        icon = NormalizeDeviceIcon(record.icon);
        iconColor = ClampDeviceColor(record.iconColor);
    }

    void Apply(ConnectionRecord& record) const {
        record.quality = ClampQuality(quality);
        record.audioOverride = ClampOverride(audioOverride);
        record.micOverride = ClampOverride(micOverride);
        record.clipboardOverride = ClampOverride(clipboardOverride);
        record.customColorDepth = ClampDepth(customDepth);
        record.customWallpaper = customWallpaper;
        record.customFontSmoothing = customFontSmoothing;
        record.customAnimations = customAnimations;
        record.customFps = customFps;
        record.usb = usb;
        record.redirectDrives = drives;
        record.redirectPrinters = false;
        record.adaptiveResolution = adaptive;
        record.fixedResolution = ClampResolutionIndex(fixedResolution);
        record.icon = NormalizeDeviceIcon(icon);
        record.iconColor = ClampDeviceColor(iconColor);
    }
};
FormState g_form;

// 目录枚举和共享文件夹检查会在网络盘、读卡器或掉线的映射盘上停住几十秒，
// 全部放到工作线程，结果回到界面线程再落地。
struct AsyncCall {
    std::function<void()> work;
    std::function<void()> done;
};

void RunOffThread(std::function<void()> work, std::function<void()> done) {
    auto* call = new AsyncCall{std::move(work), std::move(done)};
    try {
        std::thread([call] {
            call->work();
            if (!PostMessageW(g_mainWindow, kMsgAsyncDone, 0, reinterpret_cast<LPARAM>(call))) delete call;
        }).detach();
    } catch (const std::system_error&) {
        // 起不了线程就不让界面线程代它等待，按空结果收尾。
        call->done();
        delete call;
    }
}

struct SelectionPanel {
    static constexpr int pageSize = 6;
    bool open = false;
    bool usb = false;
    UsbSelection draft;
    std::vector<UsbDeviceRow> rows;
    std::wstring folder;
    std::wstring error;
    bool scanning = false;
    unsigned token = 0;
    int page = 0;
    int wheel = 0;
    int Pages() const { return std::max(1, (static_cast<int>(rows.size()) + pageSize - 1) / pageSize); }
    void Move(int delta) { page = std::clamp(page + delta, 0, Pages() - 1); }
    void Refresh();
};
SelectionPanel g_picker;
RECT g_qualityTrack{};
bool g_qualityDrag = false;

enum class FormPicker { None, Icon, Color };
FormPicker g_formPicker = FormPicker::None;
double g_formPickerAnim = 0.0;
double g_formPickerAnimFrom = 0.0;
bool g_formPickerAnimTarget = false;
ULONGLONG g_formPickerAnimStart = 0;

void ResetFormPicker() {
    if (g_mainWindow) KillTimer(g_mainWindow, kFormPickerTimerId);
    g_formPicker = FormPicker::None;
    g_formPickerAnim = 0.0;
    g_formPickerAnimFrom = 0.0;
    g_formPickerAnimTarget = false;
}

void ToggleFormPicker(FormPicker which) {
    if (g_formPicker == which) {
        g_formPickerAnimFrom = g_formPickerAnim;
        g_formPickerAnimTarget = !g_formPickerAnimTarget;
    } else {
        g_formPicker = which;
        g_formPickerAnim = 0.0;
        g_formPickerAnimFrom = 0.0;
        g_formPickerAnimTarget = true;
    }
    g_formPickerAnimStart = GetTickCount64();
    if (g_mainWindow) SetTimer(g_mainWindow, kFormPickerTimerId, kFormPickerIntervalMs, nullptr);
}

void CloseFormPicker() {
    if (g_formPicker == FormPicker::None || !g_formPickerAnimTarget) return;
    g_formPickerAnimFrom = g_formPickerAnim;
    g_formPickerAnimTarget = false;
    g_formPickerAnimStart = GetTickCount64();
    if (g_mainWindow) SetTimer(g_mainWindow, kFormPickerTimerId, kFormPickerIntervalMs, nullptr);
}

// 侧栏设备点击：未连接时单击打开配置、双击连接；已连接时单击进入会话、双击确认断开
ULONGLONG g_lastSidebarClickTick = 0;
int g_lastSidebarClickIndex = -1;
int g_pendingSidebarOpenIndex = -1;

// 断开连接确认弹窗
bool g_confirmDisconnect = false;
int g_confirmDevice = -1;

int SidebarWidth() {
    if (g_sidebarAnimating) return g_sidebarAnimWidth;
    return g_sidebarCollapsed ? kSidebarCollapsedWidth : kSidebarWidth;
}
int ContentLeft() { return SidebarWidth() + 44; }

NavItem g_nav[3] = {
    {Page::Remote,   L"远程设备", L"remote",   {}},
    {Page::Settings, L"设置",     L"settings", {}},
    {Page::About,    L"关于",     L"about",    {}},
};

// 字体（退出时销毁）
HEXFONT g_fontTitle = 0;
HEXFONT g_fontLogo = 0;
HEXFONT g_fontSection = 0;
HEXFONT g_fontSectionBig = 0;
HEXFONT g_fontBody = 0;
HEXFONT g_fontBodyBold = 0;
HEXFONT g_fontCaption = 0;
HEXFONT g_fontCaptionBold = 0;
HEXFONT g_fontSmall = 0;
HEXFONT g_fontMicro = 0;  // 9px：紧凑网速文本

// SVG 图标缓存（按 名称+颜色 缓存）
struct IconCacheEntry {
    std::wstring key;
    HEXSVG svg;
};
std::vector<IconCacheEntry> g_iconCache;

// 圆角遮罩缓存（分层窗口逐像素 alpha，实现圆角抗锯齿）
ID2D1Bitmap* g_cornerMask = nullptr;
int g_cornerMaskW = 0;
int g_cornerMaskH = 0;
float g_cornerMaskRadius = 0.0f;

// 1px 内描边叠层缓存（与窗口遮罩同源的超椭圆轮廓，逐像素抗锯齿）
ID2D1Bitmap* g_shadowOverlay = nullptr;
int g_shadowOverlayW = 0;
int g_shadowOverlayH = 0;
float g_shadowOverlayRadius = 0.0f;

// ---------------------------------------------------------------------------
// 字符串与路径工具
// ---------------------------------------------------------------------------
std::wstring Trim(const std::wstring& value) {
    size_t begin = 0;
    size_t end = value.size();
    auto isSpace = [](wchar_t c) { return c == L' ' || c == L'\t' || c == L'\r' || c == L'\n'; };
    while (begin < end && isSpace(value[begin])) ++begin;
    while (end > begin && isSpace(value[end - 1])) --end;
    return value.substr(begin, end - begin);
}

bool IsDigits(const std::wstring& value) {
    if (value.empty()) return false;
    for (wchar_t c : value) {
        if (c < L'0' || c > L'9') return false;
    }
    return true;
}

bool ParsePortText(const std::wstring& text, std::uint16_t& port) {
    const std::wstring trimmed = Trim(text);
    if (!IsDigits(trimmed)) return false;
    const unsigned long value = wcstoul(trimmed.c_str(), nullptr, 10);
    if (value < 1 || value > 65535) return false;
    port = static_cast<std::uint16_t>(value);
    return true;
}

std::wstring ToLowerAscii(const std::wstring& value) {
    std::wstring out = value;
    for (wchar_t& c : out) {
        if (c >= L'A' && c <= L'Z') c = static_cast<wchar_t>(c - L'A' + L'a');
    }
    return out;
}

// 按 MicrosoftAccount / AzureAD 约定整理用户名与域，与 Windows 凭据输入习惯保持一致。
void NormalizeRdpIdentity(std::wstring& username, std::wstring& domain) {
    username = Trim(username);
    domain = Trim(domain);
    const size_t slash = username.find(L'\\');
    if (slash != std::wstring::npos) {
        const std::wstring left = Trim(username.substr(0, slash));
        const std::wstring right = Trim(username.substr(slash + 1));
        if (!right.empty()) {
            const std::wstring leftLower = ToLowerAscii(left);
            if (leftLower == L"azuread") {
                username = L"AzureAD\\" + right;
                domain = L".";
            } else {
                username = right;
                if (leftLower == L"microsoftaccount") domain = L"MicrosoftAccount";
                else if (!left.empty()) domain = left;
            }
        }
    }
    const size_t at = username.find(L'@');
    if (at != std::wstring::npos && at > 0) {
        const std::wstring domainLower = ToLowerAscii(domain);
        if (domainLower == L"azuread") domain = L"AzureAD";
        // UPN 账号（如 user@corp.com）保持域为空，交给控件按 UPN 认证，
        // 不能一律标记为 MicrosoftAccount，否则域账号会被错误拒绝。
    }
    domain = Trim(domain);
}

// 去掉空白并转大写，仅接受 32 位十六进制字符；无效返回空串。
std::wstring NormalizeNtlmHash(const std::wstring& value) {
    std::wstring out;
    out.reserve(32);
    for (wchar_t ch : value) {
        if (iswspace(ch)) continue;
        if (ch >= L'a' && ch <= L'f') ch = static_cast<wchar_t>(ch - L'a' + L'A');
        if (!((ch >= L'0' && ch <= L'9') || (ch >= L'A' && ch <= L'F'))) return {};
        out.push_back(ch);
    }
    return out.size() == 32 ? out : std::wstring();
}

std::wstring HexFromBytes(const char* data, size_t size) {
    static const wchar_t kHex[] = L"0123456789abcdef";
    std::wstring out;
    out.reserve(size * 2);
    for (size_t i = 0; i < size; ++i) {
        const unsigned char c = static_cast<unsigned char>(data[i]);
        out.push_back(kHex[c >> 4]);
        out.push_back(kHex[c & 0x0F]);
    }
    return out;
}

std::wstring HexFromBytes(const Bytes& bytes) {
    return HexFromBytes(bytes.data(), bytes.size());
}

Bytes BytesFromHex(const std::wstring& hex) {
    if ((hex.size() & 1u) != 0u) return {};
    auto nibble = [](wchar_t c) -> int {
        if (c >= L'0' && c <= L'9') return c - L'0';
        if (c >= L'a' && c <= L'f') return c - L'a' + 10;
        if (c >= L'A' && c <= L'F') return c - L'A' + 10;
        return -1;
    };
    Bytes out;
    out.reserve(hex.size() / 2);
    for (size_t i = 0; i + 1 < hex.size(); i += 2) {
        const int hi = nibble(hex[i]);
        const int lo = nibble(hex[i + 1]);
        if (hi < 0 || lo < 0) return {};
        out.push_back(static_cast<char>((hi << 4) | lo));
    }
    return out;
}

void AppendBytes(Bytes& dst, const Bytes& src) {
    dst.insert(dst.end(), src.begin(), src.end());
}

void AppendAscii(Bytes& dst, const char* text) {
    while (*text) dst.push_back(*text++);
}

std::wstring EncodeField(const std::wstring& text) {
    return HexFromBytes(WideToUtf8(text));
}

std::wstring DecodeField(const std::wstring& hex) {
    const Bytes bytes = BytesFromHex(hex);
    return Utf8ToWide(bytes.data(), bytes.size());
}

// ---------------------------------------------------------------------------
// 本机持久化：设备、设置、密码（DPAPI）、开机自启
// ---------------------------------------------------------------------------
std::wstring ProtectSecret(const std::wstring& plain) {
    if (plain.empty()) return {};
    Bytes utf8 = WideToUtf8(plain);
    DATA_BLOB input{static_cast<DWORD>(utf8.size()), reinterpret_cast<BYTE*>(utf8.data())};
    DATA_BLOB output{};
    if (!CryptProtectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)) {
        if (!utf8.empty()) SecureZeroMemory(utf8.data(), utf8.size());
        return {};
    }
    if (!utf8.empty()) SecureZeroMemory(utf8.data(), utf8.size());
    Bytes cipher(reinterpret_cast<const char*>(output.pbData),
                 reinterpret_cast<const char*>(output.pbData) + output.cbData);
    LocalFree(output.pbData);
    return HexFromBytes(cipher);
}

std::wstring UnprotectSecret(const std::wstring& hex) {
    if (hex.empty()) return {};
    Bytes cipher = BytesFromHex(hex);
    if (cipher.empty()) return {};
    DATA_BLOB input{static_cast<DWORD>(cipher.size()), reinterpret_cast<BYTE*>(cipher.data())};
    DATA_BLOB output{};
    if (!CryptUnprotectData(&input, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &output)) {
        return {};
    }
    std::wstring plain = Utf8ToWide(reinterpret_cast<const char*>(output.pbData), output.cbData);
    if (output.pbData && output.cbData) SecureZeroMemory(output.pbData, output.cbData);
    LocalFree(output.pbData);
    return plain;
}

void WipeStoredSecrets() {
    for (auto& record : g_devices) {
        if (!record.password.empty())
            SecureZeroMemory(record.password.data(), record.password.size() * sizeof(wchar_t));
        if (!record.restrictedAdminHash.empty())
            SecureZeroMemory(record.restrictedAdminHash.data(),
                             record.restrictedAdminHash.size() * sizeof(wchar_t));
    }
}

void LoadDevices() {
    g_devices.clear();
    const std::wstring dir = AppDataDirectory();
    if (dir.empty()) return;
    const Bytes content = ReadFileBytes(dir + L"\\devices.dat");
    if (content.empty()) return;

    size_t start = 0;
    while (start < content.size()) {
        size_t end = start;
        while (end < content.size() && content[end] != '\n') ++end;
        size_t lineEnd = end;
        if (lineEnd > start && content[lineEnd - 1] == '\r') --lineEnd;
        const size_t next = (end < content.size()) ? end + 1 : end;
        if (lineEnd <= start || content[start] == '#') {
            start = next;
            continue;
        }
        std::wstring wide = Utf8ToWide(content.data() + start, lineEnd - start);
        start = next;

        std::vector<std::wstring> parts;
        size_t pos = 0;
        while (true) {
            const size_t sep = wide.find(L'|', pos);
            if (sep == std::wstring::npos) {
                parts.push_back(wide.substr(pos));
                break;
            }
            parts.push_back(wide.substr(pos, sep - pos));
            pos = sep + 1;
        }
        if (parts.size() < 5) continue;
        ConnectionRecord record;
        record.name = DecodeField(parts[0]);
        record.host = DecodeField(parts[1]);
        record.port = DecodeField(parts[2]);
        record.username = DecodeField(parts[3]);
        record.passwordCipher = parts[4];
        record.password = UnprotectSecret(parts[4]);
        if (parts.size() > 5) record.description = DecodeField(parts[5]);
        if (parts.size() > 6 && !parts[6].empty()) {
            record.quality = ClampQuality(static_cast<int>(wcstol(parts[6].c_str(), nullptr, 10)));
        }
        if (parts.size() > 7) record.redirectDrives = parts[7] == L"1";
        if (parts.size() > 8) record.redirectPrinters = parts[8] == L"1";
        if (parts.size() > 10) record.icon = NormalizeDeviceIcon(DecodeField(parts[10]));
        if (parts.size() > 11 && !parts[11].empty()) {
            record.iconColor = ClampDeviceColor(static_cast<int>(wcstol(parts[11].c_str(), nullptr, 10)));
        }
        if (parts.size() > 12) record.domain = DecodeField(parts[12]);
        if (parts.size() > 13 && !parts[13].empty()) {
            record.authMode = ClampAuthMode(static_cast<int>(wcstol(parts[13].c_str(), nullptr, 10)));
        }
        if (parts.size() > 14) record.enableNla = parts[14] != L"0";
        if (parts.size() > 15) record.adaptiveResolution = parts[15] != L"0";
        if (parts.size() > 16 && !parts[16].empty()) {
            record.fixedResolution =
                ClampResolutionIndex(static_cast<int>(wcstol(parts[16].c_str(), nullptr, 10)));
        }
        if (parts.size() > 18) {
            auto readInt = [&](size_t i, int fallback) {
                return (i < parts.size() && !parts[i].empty())
                           ? static_cast<int>(wcstol(parts[i].c_str(), nullptr, 10))
                           : fallback;
            };
            record.restrictedAdminHashCipher = parts[17];
            record.restrictedAdminHash = UnprotectSecret(parts[17]);
            record.credentialStorage = 0;
            record.blankPasswordConfirmed = readInt(19, 0) != 0;
            record.transportMode = ClampTransport(readInt(20, 0));
            record.graphicsMode = ClampGraphicsMode(readInt(21, 0));
            record.colorDepth = ClampColorDepthChoice(readInt(22, 0));
            record.audioOverride = ClampOverride(readInt(23, -1));
            record.micOverride = ClampOverride(readInt(24, -1));
            record.clipboardOverride = ClampOverride(readInt(25, -1));
            record.diagnosticsOverride = ClampOverride(readInt(26, -1));
        } else {
            // 旧版认证字段迁移
            const int legacy = record.authMode;
            if (legacy == 1) {
                record.authMode = 1;
                record.blankPasswordConfirmed = true;
                record.password.clear();
            } else if (legacy == 2) {
                record.authMode = 0;
                record.credentialStorage = 0;
            } else {
                record.authMode = 0;
            }
        }
        // 旧版把“跟随全局”写成了 0，全局开启剪贴板后旧设备仍然不通。
        const bool featureFormatV2 = parts.size() > 36 && parts[36] == L"2";
        if (!featureFormatV2)
            LegacyFeatureOverrides(record.audioOverride, record.micOverride, record.clipboardOverride);
        {
            auto readTailInt = [&](size_t i, int fallback) {
                return (i < parts.size() && !parts[i].empty())
                           ? static_cast<int>(wcstol(parts[i].c_str(), nullptr, 10))
                           : fallback;
            };
            const int legacyDepth = record.colorDepth != 0 ? record.colorDepth : g_customDepth;
            record.customColorDepth = ClampDepth(readTailInt(27, legacyDepth));
            record.customWallpaper = parts.size() > 28 ? parts[28] != L"0" : g_customWallpaper;
            record.customFontSmoothing = parts.size() > 29 ? parts[29] != L"0" : g_customFontSmoothing;
            record.customAnimations = parts.size() > 30 ? parts[30] != L"0" : g_customAnimations;
            const int fps = readTailInt(31, g_legacyFps);
            record.customFps = fps == 15 || fps == 60 ? fps : 30;
            if (parts.size() > 33)
                record.usb = UsbSelection::Load(parts[32], parts[33], parts.size() > 35 ? parts[35] : L"");
            if (parts.size() > 34 && parts[34] == L"0") record.adaptiveResolution = false;
        }
        // 不再单独保存域：把旧的「域 + 用户名」合并为 DOMAIN\user 形式
        if (!record.domain.empty()) {
            if (!record.username.empty() && record.username.find(L'\\') == std::wstring::npos &&
                record.username.find(L'@') == std::wstring::npos) {
                record.username = record.domain + L"\\" + record.username;
            }
            record.domain.clear();
        }
        if (record.port.empty()) record.port = L"3389";
        if (record.name.empty()) record.name = record.host.empty() ? L"新设备" : record.host;
        g_devices.push_back(std::move(record));
    }
}

void SaveDevices() {
    const std::wstring dir = AppDataDirectory();
    if (dir.empty()) return;
    Bytes content;
    AppendAscii(content, "# MyRDP devices v1\r\n");
    for (const auto& record : g_devices) {
        std::wstring line = EncodeField(record.name) + L"|" + EncodeField(record.host) + L"|" +
                            EncodeField(record.port) + L"|" + EncodeField(record.username) + L"|";
        if (!record.password.empty()) {
            const std::wstring protectedPassword = ProtectSecret(record.password);
            if (protectedPassword.empty()) return;
            line += protectedPassword;
        } else if (!record.passwordCipher.empty()) {
            line += record.passwordCipher;
        }
        line += L"|" + EncodeField(record.description);
        line += L"|" + std::to_wstring(ClampQuality(record.quality));
        line += L"|" + std::wstring(record.redirectDrives ? L"1" : L"0");
        line += L"|" + std::wstring(record.redirectPrinters ? L"1" : L"0");
        line += L"|0";
        line += L"|" + EncodeField(record.icon);
        line += L"|" + std::to_wstring(ClampDeviceColor(record.iconColor));
        line += L"|" + EncodeField(record.domain);
        line += L"|" + std::to_wstring(ClampAuthMode(record.authMode));
        line += L"|" + std::wstring(record.enableNla ? L"1" : L"0");
        line += L"|" + std::wstring(record.adaptiveResolution ? L"1" : L"0");
        line += L"|" + std::to_wstring(ClampResolutionIndex(record.fixedResolution));
        line += L"|";
        if (!record.restrictedAdminHash.empty()) {
            const std::wstring protectedHash = ProtectSecret(record.restrictedAdminHash);
            if (protectedHash.empty()) return;
            line += protectedHash;
        } else if (!record.restrictedAdminHashCipher.empty()) {
            line += record.restrictedAdminHashCipher;
        }
        line += L"|" + std::to_wstring(ClampCredStorage(record.credentialStorage));
        line += L"|" + std::wstring(record.blankPasswordConfirmed ? L"1" : L"0");
        line += L"|" + std::to_wstring(ClampTransport(record.transportMode));
        line += L"|" + std::to_wstring(ClampGraphicsMode(record.graphicsMode));
        line += L"|" + std::to_wstring(ClampColorDepthChoice(record.colorDepth));
        line += L"|" + std::to_wstring(ClampOverride(record.audioOverride));
        line += L"|" + std::to_wstring(ClampOverride(record.micOverride));
        line += L"|" + std::to_wstring(ClampOverride(record.clipboardOverride));
        line += L"|" + std::to_wstring(ClampOverride(record.diagnosticsOverride));
        line += L"|" + std::to_wstring(ClampDepth(record.customColorDepth));
        line += L"|" + std::wstring(record.customWallpaper ? L"1" : L"0");
        line += L"|" + std::wstring(record.customFontSmoothing ? L"1" : L"0");
        line += L"|" + std::wstring(record.customAnimations ? L"1" : L"0");
        line += L"|" + std::to_wstring(record.customFps) + record.usb.Save() + (record.adaptiveResolution ? L"|1" : L"|0") +
                L"|" + record.usb.SavePorts() + L"|2\r\n";
        AppendBytes(content, WideToUtf8(line));
    }
    WriteFileBytes(dir + L"\\devices.dat", content);
}

bool ReadAutoStart() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_READ,
                      &key) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t buffer[1024]{};
    DWORD size = sizeof(buffer);
    DWORD type = 0;
    const bool exists = RegQueryValueExW(key, L"MyRDP", nullptr, &type, reinterpret_cast<LPBYTE>(buffer),
                                         &size) == ERROR_SUCCESS &&
                        type == REG_SZ && buffer[0] != L'\0';
    RegCloseKey(key);
    return exists;
}

void ApplyAutoStart(bool enable) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, KEY_SET_VALUE,
                      &key) != ERROR_SUCCESS) {
        return;
    }
    if (enable) {
        wchar_t exePath[MAX_PATH]{};
        GetModuleFileNameW(nullptr, exePath, MAX_PATH);
        std::wstring value = L"\"" + std::wstring(exePath) + L"\"";
        RegSetValueExW(key, L"MyRDP", 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                       static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
    } else {
        RegDeleteValueW(key, L"MyRDP");
    }
    RegCloseKey(key);
}

void LoadSettings() {
    const std::wstring dir = AppDataDirectory();
    if (!dir.empty()) {
        const Bytes content = ReadFileBytes(dir + L"\\settings.ini");
        size_t start = 0;
        while (start < content.size()) {
            size_t end = start;
            while (end < content.size() && content[end] != '\n') ++end;
            size_t lineEnd = end;
            if (lineEnd > start && content[lineEnd - 1] == '\r') --lineEnd;
            const size_t next = (end < content.size()) ? end + 1 : end;
            const char* line = content.data() + start;
            const size_t lineLen = lineEnd - start;
            start = next;
            const char* eq = static_cast<const char*>(memchr(line, '=', lineLen));
            if (!eq) continue;
            std::wstring key = Utf8ToWide(line, static_cast<size_t>(eq - line));
            std::wstring value = Utf8ToWide(eq + 1, static_cast<size_t>((line + lineLen) - (eq + 1)));
            const wchar_t v = value.empty() ? L'0' : value[0];
            if (key == L"remote_audio") g_enableAudio = v != L'0';
            else if (key == L"remote_microphone") g_enableMic = v == L'1';
            else if (key == L"clipboard_sync") g_enableClipboard = v != L'0';
            else if (key == L"sidebar_collapsed") g_sidebarCollapsed = v == L'1';
            else if (key == L"custom_color_depth") {
                g_customDepth = ClampDepth(static_cast<int>(wcstol(value.c_str(), nullptr, 10)));
            }
            else if (key == L"custom_wallpaper") g_customWallpaper = v != L'0';
            else if (key == L"custom_font_smoothing") g_customFontSmoothing = v != L'0';
            else if (key == L"custom_animations") g_customAnimations = v != L'0';
            else if (key == L"auth_mode") g_authMode = ClampAuthMode(static_cast<int>(wcstol(value.c_str(), nullptr, 10)));
            else if (key == L"enable_nla") g_security = v == L'0' ? 2 : 0;
            else if (key == L"security_mode") g_security = std::clamp(wcstol(value.c_str(), nullptr, 10), 0L, 2L);
            else if (key == L"keep_alive") g_keepAlive = std::clamp(wcstol(value.c_str(), nullptr, 10), 0L, 4L);
            else if (key == L"pointer_style") g_pointerStyle = std::clamp(wcstol(value.c_str(), nullptr, 10), 0L, 2L);
            else if (key == L"transport_mode") g_transportMode = ClampTransport(static_cast<int>(wcstol(value.c_str(), nullptr, 10)));
            else if (key == L"qoe_feedback") g_qoeFeedback = value == L"1";
            else if (key == L"screenshot_enabled") screenshot::enabled = value == L"1";
            else if (key == L"screenshot_picker") screenshot::picker = value != L"0";
            else if (key == L"screenshot_key") {
                const auto packed = wcstoul(value.c_str(), nullptr, 10);
                if (screenshot::Valid(LOWORD(packed), HIWORD(packed))) {
                    screenshot::key = LOWORD(packed);
                    screenshot::modifiers = HIWORD(packed);
                }
            }
            else if (key == L"screenshot_color1" || key == L"screenshot_color2") {
                wchar_t* end = nullptr;
                auto color = wcstoul(value.c_str(), &end, 10);
                if (!value.empty() && !*end) snip_load_color(key.back() - L'1', color);
            }
            else if (key == L"screenshot_hidden") screenshot::LoadHidden(value);
            else if (key == L"pause_background") g_pauseBackground = value == L"1";
            else if (key == L"fps_choice") g_legacyFps = value == L"1" ? 15 : value == L"3" ? 60 : 30;
            else if (key == L"hardware_decode") g_hardwareDecode = value == L"1";
            else if (key == L"prefer_hevc") g_preferHevc = value == L"1";
            // 旧配置没有 video_codec_mode 时保持无损 RGB，避免历史 prefer_hevc=1 继续触发粉色块。
            else if (key == L"video_codec_mode")
                g_videoCodecMode = std::clamp(wcstol(value.c_str(), nullptr, 10), 0L, 2L);
            else if (key == L"graphics_mode") g_graphicsMode = ClampGraphicsMode(static_cast<int>(wcstol(value.c_str(), nullptr, 10)));
            else if (key == L"shared_folder") g_sharedFolder = Trim(value);
        }
    }
    g_autoStart = ReadAutoStart();
}

void SaveSettings() {
    const std::wstring dir = AppDataDirectory();
    if (dir.empty()) return;
    std::wstring content;
    content += L"remote_audio=" + std::to_wstring(g_enableAudio ? 1 : 0) + L"\r\n";
    content += L"remote_microphone=" + std::to_wstring(g_enableMic ? 1 : 0) + L"\r\n";
    content += L"clipboard_sync=" + std::to_wstring(g_enableClipboard ? 1 : 0) + L"\r\n";
    content += L"sidebar_collapsed=" + std::to_wstring(g_sidebarCollapsed ? 1 : 0) + L"\r\n";
    content += L"custom_color_depth=" + std::to_wstring(g_customDepth) + L"\r\n";
    content += L"custom_wallpaper=" + std::to_wstring(g_customWallpaper ? 1 : 0) + L"\r\n";
    content += L"custom_font_smoothing=" + std::to_wstring(g_customFontSmoothing ? 1 : 0) + L"\r\n";
    content += L"custom_animations=" + std::to_wstring(g_customAnimations ? 1 : 0) + L"\r\n";
    content += L"auth_mode=" + std::to_wstring(ClampAuthMode(g_authMode)) + L"\r\n";
    content += L"security_mode=" + std::to_wstring(g_security) + L"\r\n";
    content += L"keep_alive=" + std::to_wstring(g_keepAlive) + L"\r\n";
    content += L"pointer_style=" + std::to_wstring(g_pointerStyle) + L"\r\n";
    content += L"transport_mode=" + std::to_wstring(ClampTransport(g_transportMode)) + L"\r\n";
    content += L"qoe_feedback=" + std::to_wstring(g_qoeFeedback) + L"\r\n";
    content += L"screenshot_enabled=" + std::to_wstring(screenshot::enabled) + L"\r\n";
    content += L"screenshot_picker=" + std::to_wstring(screenshot::picker) + L"\r\n";
    content += L"screenshot_key=" + std::to_wstring(MAKELONG(screenshot::key, screenshot::modifiers)) + L"\r\n";
    content += L"screenshot_color1=" + std::to_wstring(snip_color(0)) + L"\r\n";
    content += L"screenshot_color2=" + std::to_wstring(snip_color(1)) + L"\r\n";
    content += L"screenshot_hidden=" + screenshot::Hidden() + L"\r\n";
    content += L"pause_background=" + std::to_wstring(g_pauseBackground) + L"\r\n";
    content += L"hardware_decode=" + std::to_wstring(g_hardwareDecode) + L"\r\n";
    content += L"prefer_hevc=" + std::to_wstring(g_preferHevc) + L"\r\n";
    content += L"video_codec_mode=" + std::to_wstring(g_videoCodecMode) + L"\r\n";
    content += L"graphics_mode=" + std::to_wstring(ClampGraphicsMode(g_graphicsMode)) + L"\r\n";
    content += L"shared_folder=" + g_sharedFolder + L"\r\n";
    WriteFileBytes(dir + L"\\settings.ini", WideToUtf8(content));
}

// Windows 按路径缓存可执行文件图标，覆盖同名 exe 后桌面和资源管理器仍显示旧图标。
// 可执行文件更新后首次启动时通知外壳关联已变化，强制重新提取图标以匹配内嵌的最新图标。
void RefreshShellIconIfExecutableChanged() {
    wchar_t exePath[MAX_PATH]{};
    if (!GetModuleFileNameW(nullptr, exePath, MAX_PATH)) return;
    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (!GetFileAttributesExW(exePath, GetFileExInfoStandard, &info)) return;
    wchar_t stamp[96]{};
    _snwprintf(stamp, 95, L"%08lX%08lX%08lX%08lX", info.ftLastWriteTime.dwHighDateTime,
               info.ftLastWriteTime.dwLowDateTime, info.nFileSizeHigh, info.nFileSizeLow);
    const std::wstring dir = AppDataDirectory();
    if (dir.empty()) return;
    const std::wstring file = dir + L"\\shell-icon.stamp";
    if (Utf8ToWide(ReadFileBytes(file)) == stamp) return;
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
    WriteFileBytes(file, WideToUtf8(stamp));
}

// ---------------------------------------------------------------------------
// 绘制工具
// ---------------------------------------------------------------------------
template<class Draw>
void WithBrush(EXARGB color, Draw draw) {
    HEXBRUSH brush = _brush_create(color);
    if (!brush) return;
    draw(brush);
    _brush_destroy(brush);
}

void FillBox(HEXCANVAS canvas, EXARGB color, const RECT& rc) {
    WithBrush(color, [&](HEXBRUSH brush) {
        _canvas_fillrect(canvas, brush, static_cast<FLOAT>(rc.left), static_cast<FLOAT>(rc.top),
                         static_cast<FLOAT>(rc.right), static_cast<FLOAT>(rc.bottom));
    });
}

void FillRounded(HEXCANVAS canvas, EXARGB color, const RECT& rc, float radius) {
    WithBrush(color, [&](HEXBRUSH brush) {
        _canvas_fillroundedrect(canvas, brush, static_cast<FLOAT>(rc.left), static_cast<FLOAT>(rc.top),
                                static_cast<FLOAT>(rc.right), static_cast<FLOAT>(rc.bottom), radius, radius);
    });
}

// 用描边画外框：_canvas_fillrect 系列会内缩 0.5px，直接填充边框会变成两条半透明线。
void RoundedOutline(HEXCANVAS canvas, EXARGB border, const RECT& rc, float radius, int thickness) {
    WithBrush(border, [&](HEXBRUSH brush) {
        _canvas_drawroundedrect(canvas, brush, static_cast<FLOAT>(rc.left), static_cast<FLOAT>(rc.top),
                                static_cast<FLOAT>(rc.right), static_cast<FLOAT>(rc.bottom), radius, radius,
                                static_cast<FLOAT>(thickness), 0);
    });
}

void RoundedBox(HEXCANVAS canvas, EXARGB fill, EXARGB border, const RECT& rc, float radius) {
    FillRounded(canvas, fill, rc, radius);
    RoundedOutline(canvas, border, rc, radius, 1);
}

void RoundedBoxThick(HEXCANVAS canvas, EXARGB fill, EXARGB border, const RECT& rc, float radius, int thickness) {
    FillRounded(canvas, fill, rc, radius);
    RoundedOutline(canvas, border, rc, radius, thickness);
}

void Dot(HEXCANVAS canvas, EXARGB color, int cx, int cy, int radius) {
    WithBrush(color, [&](HEXBRUSH brush) {
        _canvas_fillellipse(canvas, brush, static_cast<FLOAT>(cx), static_cast<FLOAT>(cy),
                            static_cast<FLOAT>(radius), static_cast<FLOAT>(radius));
    });
}

void CircleBox(HEXCANVAS canvas, EXARGB fill, EXARGB border, int cx, int cy, int radius) {
    Dot(canvas, border, cx, cy, radius);
    Dot(canvas, fill, cx, cy, radius - 1);
}

void FillCircleBox(HEXCANVAS canvas, EXARGB fill, EXARGB border, float cx, float cy, float radius) {
    if (radius <= 0.0f) return;
    WithBrush(border, [&](HEXBRUSH brush) { _canvas_fillellipse(canvas, brush, cx, cy, radius, radius); });
    const float inner = radius - 1.0f;
    if (inner <= 0.0f) return;
    WithBrush(fill, [&](HEXBRUSH brush) { _canvas_fillellipse(canvas, brush, cx, cy, inner, inner); });
}

void LineH(HEXCANVAS canvas, EXARGB color, int x1, int x2, int y) {
    WithBrush(color, [&](HEXBRUSH brush) {
        _canvas_drawline(canvas, brush, static_cast<FLOAT>(x1), static_cast<FLOAT>(y), static_cast<FLOAT>(x2),
                         static_cast<FLOAT>(y), 1.0f, 0);
    });
}

void Label(HEXCANVAS canvas, HEXFONT font, EXARGB color, const wchar_t* text, const RECT& rc,
           UINT flags = DT_LEFT | DT_VCENTER | DT_SINGLELINE) {
    _canvas_drawtext(canvas, font, color, text, -1, flags | DT_NOPREFIX, static_cast<FLOAT>(rc.left),
                     static_cast<FLOAT>(rc.top), static_cast<FLOAT>(rc.right), static_cast<FLOAT>(rc.bottom));
}

HEXSVG GetSvg(const wchar_t* name, EXARGB color) {
    wchar_t key[160]{};
    _snwprintf(key, 159, L"%s#%08X", name, static_cast<unsigned>(color));
    for (const auto& entry : g_iconCache) {
        if (entry.key == key) return entry.svg;
    }

    static std::wstring baseDir;
    if (baseDir.empty()) {
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(nullptr, path, MAX_PATH);
        wchar_t* slash = wcsrchr(path, L'\\');
        if (slash) *(slash + 1) = L'\0';
        baseDir = std::wstring(path) + L"assets\\icons\\";
    }

    std::wstring file = baseDir + name + L".svg";
    HEXSVG svg = 0;
    const bool isLogo = wcscmp(name, L"logo") == 0;
    const bool metric = !wcscmp(name, L"signal") || !wcscmp(name, L"transfer");
    bool loaded = !isLogo && !metric && _svg_createfromfile(file.c_str(), &svg) && svg;
    if (!loaded) {
        svg = 0;
        for (const auto& icon : kEmbeddedIcons) {
            if (wcscmp(icon.name, name) == 0) {
                loaded = _svg_create(icon.data, &svg) && svg;
                break;
            }
        }
    }
    if (loaded) {
        if (!isLogo) {
            _svg_setstrokecolor(svg, color, 0.0f);
            _svg_setfillcolor(svg, color);
        }
        g_iconCache.push_back({key, svg});
        return svg;
    }
    return 0;
}

void Icon(HEXCANVAS canvas, const wchar_t* name, int x, int y, int size, EXARGB color) {
    HEXSVG svg = GetSvg(name, color);
    if (svg) {
        _canvas_drawsvg(canvas, svg, static_cast<FLOAT>(x), static_cast<FLOAT>(y), static_cast<FLOAT>(size),
                        static_cast<FLOAT>(size));
    }
}

// 截图窗口用 GDI 合成。窗口绑定画布与 SVG 光栅化使用独立的 D2D 上下文。
static BOOL RenderSnipIcons(uint32_t* pixels, int size) {
    static constexpr struct { SnipTool tool; const char* svg; } icons[] = {
#include "SnipVectors.inc"
    };
    static_assert(std::size(icons) == TOOL_COUNT);
    const int width = TOOL_COUNT * size;
    HEXCANVAS canvas = _canvas_createfromexdui(g_exDui, width, size, 0);
    if (!canvas) return FALSE;
    bool ok = _canvas_begindraw(canvas) && _canvas_clear(canvas, 0);
    for (const auto& icon : icons) {
        HEXSVG svg = 0;
        if (!_svg_create(icon.svg, &svg) || !svg) {
            ok = false;
            break;
        }
        ok = _canvas_drawsvg(canvas, svg, static_cast<float>(size * icon.tool), 0,
                             static_cast<float>(size), static_cast<float>(size)) && ok;
        _svg_destroy(svg);
    }
    _canvas_enddraw(canvas);
    HEXIMAGE image = 0;
    ok = ok && _img_createfromcanvas(canvas, &image);
    if (image) {
        EX_BITMAPDATA data{};
        ok = _img_lock(image, nullptr, 1, 0, &data);
        if (ok) {
            const auto* src = static_cast<const BYTE*>(data.scan0);
            for (int y = 0; y < size; ++y)
                memcpy(pixels + y * width, src + y * data.stride, width * sizeof(uint32_t));
            _img_unlock(image, &data);
        }
        _img_destroy(image);
    }
    _canvas_destroy(canvas);
    return ok;
}

void DestroyIconCache() {
    for (auto& entry : g_iconCache) {
        if (entry.svg) _svg_destroy(entry.svg);
    }
    g_iconCache.clear();
}

bool IsHover(HotAction action, int index = 0) {
    return g_hoverAction == action && g_hoverIndex == index;
}

bool IsPressed(HotAction action, int index = 0) {
    return g_pressedAction == action && g_pressedIndex == index;
}

std::vector<Hotspot>& ActiveHotspots() {
    return g_overlayPainting ? g_overlayHotspots : g_hotspots;
}

void AddHotspot(const RECT& rc, HotAction action, int index = 0) {
    ActiveHotspots().push_back({rc, action, index});
}

const Hotspot* FindHotspotIn(const std::vector<Hotspot>& list, int x, int y) {
    for (int i = static_cast<int>(list.size()) - 1; i >= 0; --i) {
        const RECT& rc = list[i].rc;
        if (x >= rc.left && x < rc.right && y >= rc.top && y < rc.bottom) return &list[i];
    }
    return nullptr;
}

const Hotspot* FindHotspot(int x, int y) { return FindHotspotIn(g_hotspots, x, y); }

// ---------------------------------------------------------------------------
// 按钮绘制
// ---------------------------------------------------------------------------
void DrawPrimaryButton(HEXCANVAS canvas, const RECT& rc, const wchar_t* text, HotAction action, int index = 0,
                       const wchar_t* icon = nullptr) {
    EXARGB color = kPrimary;
    if (IsPressed(action, index)) color = kPrimaryPressed;
    else if (IsHover(action, index)) color = kPrimaryHover;
    FillRounded(canvas, color, rc, 10);
    RECT textRc = rc;
    if (icon) {
        const int iconSize = 16;
        const int cy = (rc.top + rc.bottom) / 2;
        Icon(canvas, icon, rc.left + 16, cy - iconSize / 2, iconSize, kWhite);
        textRc.left = rc.left + 32;
        textRc.right = rc.right - 6;
    }
    Label(canvas, g_fontBodyBold, kWhite, text, textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    AddHotspot(rc, action, index);
}

void DrawSecondaryButton(HEXCANVAS canvas, const RECT& rc, const wchar_t* text, HotAction action, int index = 0) {
    const bool hover = IsHover(action, index);
    const bool pressed = IsPressed(action, index);
    RoundedBox(canvas, pressed ? kGhostHover : (hover ? ExARGB(245, 248, 253, 255) : kWhite),
               hover ? ExARGB(112, 128, 149, 255) : kInputBorder, rc, 10.0f);
    Label(canvas, g_fontBodyBold, kTextBody, text, rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    AddHotspot(rc, action, index);
}

int MeasureTextWidth(HEXCANVAS canvas, HEXFONT font, const wchar_t* text, int height);

void DrawGhostButton(HEXCANVAS canvas, const RECT& rc, const wchar_t* text, EXARGB textColor, HotAction action,
                     int index = 0, EXARGB hoverBg = kGhostHover, const wchar_t* icon = nullptr) {
    const bool hover = IsHover(action, index);
    const bool pressed = IsPressed(action, index);
    if (hover || pressed) FillRounded(canvas, hoverBg, rc, 8);
    RECT textRc = rc;
    if (icon) {
        // 图标与文字作为一组整体水平居中，两者都按按钮垂直中线对齐。
        constexpr int iconSize = 15;
        constexpr int gap = 5;
        const int height = static_cast<int>(rc.bottom - rc.top);
        const int buttonWidth = static_cast<int>(rc.right - rc.left);
        const int textWidth = MeasureTextWidth(canvas, g_fontCaptionBold, text, height);
        const int contentWidth = iconSize + gap + textWidth;
        const int startX = static_cast<int>(rc.left) + std::max(6, (buttonWidth - contentWidth) / 2);
        const int iconTop = static_cast<int>(rc.top + rc.bottom - iconSize) / 2;
        Icon(canvas, icon, startX, iconTop, iconSize, textColor);
        textRc.left = startX + iconSize + gap;
        textRc.right = rc.right - 4;
        Label(canvas, g_fontCaptionBold, textColor, text, textRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    } else {
        Label(canvas, g_fontCaptionBold, textColor, text, textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    AddHotspot(rc, action, index);
}

void DrawToggle(HEXCANVAS canvas, const RECT& rc, bool on, HotAction action, bool enabled = true) {
    FillRounded(canvas, !enabled ? kDisabledOnBg : (on ? kPrimary : kToggleOff), rc,
                static_cast<float>((rc.bottom - rc.top) / 2));
    const int knob = (rc.bottom - rc.top) - 6;
    const int kx = on ? rc.right - 3 - knob : rc.left + 3;
    Dot(canvas, enabled ? kWhite : ExARGB(248, 250, 252, 255), kx + knob / 2, (rc.top + rc.bottom) / 2, knob / 2);
    if (enabled) AddHotspot(rc, action, 0);
}

void DrawCheckRow(HEXCANVAS canvas, const RECT& rc, const wchar_t* label, bool checked, HotAction action,
                  int index) {
    const bool hover = IsHover(action, index);
    if (hover) FillRounded(canvas, kRowHover, rc, 8);
    const int box = 18;
    const int top = rc.top + (rc.bottom - rc.top - box) / 2;
    RECT boxRc{rc.left + 2, top, rc.left + 2 + box, top + box};
    if (checked) RoundedBox(canvas, kPrimary, kPrimary, boxRc, 5.0f);
    else RoundedBox(canvas, hover ? kRowHover : kWhite, hover ? kPrimary : kInputBorder, boxRc, 5.0f);
    if (checked) Icon(canvas, L"check", boxRc.left + 3, boxRc.top + 3, 12, kWhite);
    RECT textRc{boxRc.right + 10, rc.top, rc.right - 8, rc.bottom};
    Label(canvas, g_fontBody, checked ? kTextTitle : kTextBody, label, textRc);
    AddHotspot(rc, action, index);
}

void DrawCard(HEXCANVAS canvas, const RECT& rc) {
    RoundedBox(canvas, kWhite, kCardBorder, rc, 14.0f);
}

// ---------------------------------------------------------------------------
// 侧边栏与窗口关闭按钮
// ---------------------------------------------------------------------------
bool SessionIsActive();

std::wstring TransferRate(double bytesPerSecond) {
    std::wstring value, unit;
    SplitTransferRate(bytesPerSecond, value, unit);
    return value + L" " + unit;
}

int MeasureTextWidth(HEXCANVAS canvas, HEXFONT font, const wchar_t* text, int height) {
    FLOAT tw = 0, th = 0;
    _canvas_calctextsize(canvas, font, text, -1, DT_SINGLELINE, 4096, height, &tw, &th);
    return static_cast<int>(std::ceil(tw));
}

// 所有设备共用固定列宽，网速变化时图标、数值和单位不左右跳动。
constexpr int kMetricIconSize = 16;
constexpr int kMetricValueWidth = 22; // 10 px 微软雅黑 UI 的 “88.8” 加边距
constexpr int kMetricUnitWidth = 26;
constexpr int kMetricWidth = kMetricIconSize + 2 + kMetricValueWidth + 3 + kMetricUnitWidth;
PerformanceTip g_tip;
constexpr UINT_PTR kTipTimer = 0x544950;

void CloseTip() {
    if (!g_tip.session) return;
    KillTimer(g_mainWindow, kTipTimer);
    auto* entry = g_sessions.Lookup(g_tip.session);
    g_tip.Close(entry ? &entry->window : nullptr);
}

void HoverTip(HWND source, const Hotspot* hit) {
    const auto mode = hit ? hit->detail : DetailMode::Closed;
    auto* entry = IsNetworkDetail(mode) ? g_sessions.Find(hit->index) :
                  mode != DetailMode::Closed ? &Current() : nullptr;
    if (!entry || entry->window.State() != RdpWindowState::Connected || g_confirmDisconnect ||
        g_bootAnimating || g_splashActive) {
        CloseTip();
        return;
    }
    if (g_tip.session == entry->id && g_tip.mode == mode && source == g_tip.source) return;
    CloseTip();
    if (g_tip.Open(source, hit->rc, mode, entry->id, entry->window, entry->title) &&
        !SetTimer(g_mainWindow, kTipTimer, 60, nullptr)) CloseTip();
}

void CheckTip() {
    if (!g_tip.session) return;
    POINT p{};
    const auto source = g_tip.source;
    if (!IsWindowVisible(source) || IsIconic(g_mainWindow) || !GetCursorPos(&p) ||
        GetAncestor(WindowFromPoint(p), GA_ROOT) != source || !ScreenToClient(source, &p)) {
        CloseTip();
        return;
    }
    const auto* hit = FindHotspotIn(source == g_overlayWindow ? g_overlayHotspots : g_hotspots, p.x, p.y);
    HoverTip(source, hit);
    if (auto* entry = g_sessions.Lookup(g_tip.session)) g_tip.Refresh(entry->window);
}

// Compare with what was actually painted, including repaints between timer
// ticks. Only visible metrics can trigger a layered window refresh.
struct PaintedDeviceRate {
    std::uintptr_t session;
    long rtt;
    double download;
};
struct PaintedStatus {
    std::vector<PaintedDeviceRate> devices;
    std::wstring video, upload, download;
    bool Changed() const {
        if (g_page == Page::Session && video != Current().window.VideoStatus()) return true;
        if (!upload.empty() && (upload != TransferRate(TotalRate(true)) ||
                               download != TransferRate(TotalRate(false)))) return true;
        for (const auto& row : devices) {
            const auto* entry = g_sessions.Lookup(row.session);
            if (!entry || !entry->window.HasNetworkStatus()) {
                if (row.download >= 0) return true;
            } else if (row.rtt != entry->window.NetworkRttMs() ||
                       row.download != entry->window.DownloadBytesPerSecond()) return true;
        }
        return false;
    }
};
PaintedStatus g_paintedStatus;

struct SidebarMetricLine {
    const wchar_t* icon = L"";
    std::wstring value;
    std::wstring unit;
    EXARGB color = 0;
};

void DrawSidebarMetricPair(HEXCANVAS canvas, const SidebarMetricLine& first, const SidebarMetricLine& second,
                           int right, int top, int height, int gap) {
    constexpr int iconSize = kMetricIconSize;
    const int left = right - kMetricWidth;
    const int valueColLeft = left + iconSize + 2;
    const int unitColLeft = right - kMetricUnitWidth;
    auto drawLine = [&](const SidebarMetricLine& line, int lineTop) {
        Icon(canvas, line.icon, left, lineTop + (height - iconSize) / 2, iconSize, line.color);
        RECT valueRc{valueColLeft, lineTop, unitColLeft - 3, lineTop + height};
        Label(canvas, g_fontSmall, line.color, line.value.c_str(), valueRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        if (!line.unit.empty()) {
            RECT unitRc{unitColLeft, lineTop, right, lineTop + height};
            Label(canvas, g_fontSmall, kTextMuted, line.unit.c_str(), unitRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        }
    };
    drawLine(first, top);
    drawLine(second, top + height + gap);
}

// 全局上传/下载速度：水平排列（上传在左、下载在右），整体右对齐于 right；返回最左侧边界。
int DrawGlobalRatesHorizontal(HEXCANVAS canvas, HEXFONT font, int right, int top, int height, int gap) {
    if (!AnyConnected()) return right;
    g_paintedStatus.upload = TransferRate(TotalRate(true));
    g_paintedStatus.download = TransferRate(TotalRate(false));
    const std::wstring upload = L"↑ " + g_paintedStatus.upload;
    const std::wstring download = L"↓ " + g_paintedStatus.download;
    const int downWidth = std::max(1, MeasureTextWidth(canvas, font, download.c_str(), height));
    const int upWidth = std::max(1, MeasureTextWidth(canvas, font, upload.c_str(), height));
    const int downLeft = right - downWidth;
    const int upLeft = downLeft - gap - upWidth;
    RECT downRc{downLeft, top, right, top + height};
    RECT upRc{upLeft, top, downLeft - gap, top + height};
    Label(canvas, font, kPrimary, download.c_str(), downRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    Label(canvas, font, kAmber, upload.c_str(), upRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    return upLeft;
}

// 两行共用固定列，数值按 88.8 预留。箭头、单位不随速率或单位变化而移动。
void DrawSidebarGlobalRates(HEXCANVAS canvas, int navTopExpanded, bool collapsed) {
    if (!AnyConnected()) return;
    const HEXFONT font = collapsed ? g_fontMicro : g_fontBody;
    const int rowHeight = collapsed ? 17 : 22;
    // 折叠时网速位于最上方的会话按钮之上，展开时位于断开按钮左侧。
    const int bottom = navTopExpanded + (collapsed ? (Current().window.CanOpenSharedFolder() ? -103 : -59) : 38);
    auto drawRate = [&](int top, bool upload, EXARGB color) {
        std::wstring value, unit;
        SplitTransferRate(TotalRate(upload), value, unit);
        const int end = top + rowHeight;
        const RECT arrow = collapsed ? RECT{2, top, 14, end} : RECT{20, top, 42, end};
        const RECT number = collapsed ? RECT{15, top, 35, end} : RECT{48, top, 88, end};
        const RECT suffix = collapsed ? RECT{37, top, 61, end} : RECT{96, top, 146, end};
        Label(canvas, font, color, upload ? L"↑" : L"↓", arrow, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        Label(canvas, font, color, value.c_str(), number, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        Label(canvas, font, color, unit.c_str(), suffix);
    };
    drawRate(bottom - 2 * rowHeight, true, kAmber);
    drawRate(bottom - rowHeight, false, kPrimary);
}

// 窗口模式顶部全局网速，靠右排列；返回最左侧边界供标题区域避让。
int DrawHeaderGlobalRates(HEXCANVAS canvas, int right, int top, int height) {
    return DrawGlobalRatesHorizontal(canvas, g_fontSmall, right, top, height, 10);
}

void DrawSidebar(HEXCANVAS canvas, const RECT& client) {
    // 全屏先浮出折叠栏，手动展开独立于窗口模式的折叠状态。
    const int visibleWidth = g_sessionFullscreen ? (g_fullscreenSidebarExpanded ? kSidebarWidth : kSidebarCollapsedWidth)
                                               : SidebarWidth();
    const bool animating = !g_sessionFullscreen && g_sidebarAnimating;
    // 缩展动画期间使用展开布局并按当前宽度裁切，动画结束后再切换到折叠布局
    const bool collapsed = g_sessionFullscreen ? !g_fullscreenSidebarExpanded
                                              : (g_sidebarCollapsed && !g_sidebarAnimating);
    const int width = collapsed ? kSidebarCollapsedWidth : kSidebarWidth;
    RECT sidebar{0, 0, visibleWidth, client.bottom};
    FillBox(canvas, kSidebarBg, sidebar);
    // 全屏浮栏使用与主窗口相同的四边内描边，无需再画右侧分隔线。
    if (!g_sessionFullscreen && visibleWidth > 0) {
        const FLOAT bx = static_cast<FLOAT>(visibleWidth - 1);
        WithBrush(kSidebarBorder, [&](HEXBRUSH borderBrush) {
            _canvas_drawline(canvas, borderBrush, bx, 0.0f, bx, static_cast<FLOAT>(client.bottom), 1.0f, 0);
        });
    }
    if (animating) _canvas_cliprect(canvas, 0, 0, visibleWidth, client.bottom);

    // 推移进度：0 = 展开态，1 = 折叠态；动画期间展开态内容整体向左推出/滑出，由左侧边缘遮掩
    const double push = g_sessionFullscreen ? (collapsed ? 1.0 : 0.0)
                            : (animating ? std::clamp((kSidebarWidth - static_cast<double>(visibleWidth)) /
                                                          (kSidebarWidth - kSidebarCollapsedWidth),
                                                      0.0, 1.0)
                                         : (g_sidebarCollapsed ? 1.0 : 0.0));
    const int chromeDx =
        -static_cast<int>(std::lround((kSidebarWidth - kSidebarCollapsedWidth + 5) * push));

    // 顶部标志：展开时显示；折叠时随展开态内容向左推出，折叠完成后隐藏
    constexpr int logoSize = 26;
    constexpr int logoX = 21;
    if (!collapsed || animating) {
        const int logoRight = logoX + chromeDx + logoSize;
        if (logoRight + 80 > 0) {
            Icon(canvas, L"logo", logoX + chromeDx, 14, logoSize, kPrimary);
            RECT logoText{logoX + logoSize + 10 + chromeDx, 12, width - 48 + chromeDx, 44};
            Label(canvas, g_fontLogo, kTextTitle, L"MyRDP", logoText);
            RECT logoHit{std::max(0, chromeDx), 6, std::min(visibleWidth, 52 + chromeDx), 48};
            if (logoRight > 0 && logoHit.right > logoHit.left) AddHotspot(logoHit, HotAction::NavRemote);
        }
    }

    // 展开时底部横向为 设置 - 关于 - 增加；折叠后仅保留左下角的增加按钮，且纵向位置不变
    const int navTopExpanded = client.bottom - 10 - 40;
    const int listBottom = navTopExpanded - (SessionIsActive() ? 142 : 6);
    g_sidebarCapacity = std::max(1, (listBottom - 74 + 20) / 60);
    g_sidebarFirst = std::clamp(g_sidebarFirst, 0, std::max(0, int(g_devices.size()) - g_sidebarCapacity));
    const RECT toggleCollapsed{13, 10, 49, 46};
    const RECT toggleExpanded{kSidebarWidth - 44, 10, kSidebarWidth - 8, 46};
    const RECT plusCollapsed{14, navTopExpanded + 3, 48, navTopExpanded + 37};
    const RECT plusExpanded{180, navTopExpanded + 3, 214, navTopExpanded + 37};
    auto mixRect = [&](const RECT& a, const RECT& b) {
        auto mix = [&](LONG x, LONG y) { return static_cast<LONG>(std::lround(x + (y - x) * push)); };
        return RECT{mix(a.left, b.left), mix(a.top, b.top), mix(a.right, b.right), mix(a.bottom, b.bottom)};
    };
    const RECT settingsExpanded{10, navTopExpanded, 88, navTopExpanded + 40};
    const RECT aboutExpanded{92, navTopExpanded, 170, navTopExpanded + 40};

    auto fadeColor = [](EXARGB color, double alpha) -> EXARGB {
        double clamped = std::max(0.0, std::min(1.0, alpha));
        clamped = std::round(clamped * 10.0) / 10.0;  // 限制透明度档位，避免动画期间大量不同颜色的 SVG 缓存
        return ExARGB(ExGetR(color), ExGetG(color), ExGetB(color),
                      static_cast<BYTE>(std::lround(ExGetA(color) * clamped)));
    };
    auto addHotspot = [&](const RECT& rc, HotAction action, int index = 0) {
        RECT hit = rc;
        if (animating) {
            if (action == HotAction::NavSettings || action == HotAction::NavAbout)
                hit.left = std::max(hit.left, plusCollapsed.left);
            hit.right = std::min<LONG>(hit.right, visibleWidth);
            if (hit.left >= hit.right) return;
        }
        AddHotspot(hit, action, index);
    };

    // 折叠 / 展开按钮：使用侧栏图标，放大到 22px 并加深描边以保证辨识度
    const bool toggleHover = IsHover(HotAction::SidebarToggle);
    const EXARGB toggleColor = toggleHover ? kPrimary : ExARGB(32, 33, 22, 255);
    auto drawToggle = [&](const RECT& rc, const wchar_t* icon, EXARGB color) {
        Icon(canvas, icon, rc.left + 7, rc.top + 7, 22, color);
        addHotspot(rc, HotAction::SidebarToggle);
    };

    const Page highlightPage = (g_page == Page::Session || g_page == Page::Form) ? Page::Remote : g_page;
    auto drawNav = [&](NavItem& item, HotAction action, const RECT& rc, bool compact, double alpha) {
        if (!animating) item.rect = rc;
        const bool selected = (highlightPage == item.page);
        const bool hover = IsHover(action);
        const float pillRadius = static_cast<float>(rc.bottom - rc.top) * 0.5f;
        if (selected) FillRounded(canvas, fadeColor(kWhite, alpha), rc, pillRadius);
        else if (hover) FillRounded(canvas, fadeColor(ExARGB(245, 248, 253, 255), alpha), rc, pillRadius);
        const EXARGB iconColor = fadeColor(selected ? kPrimary : kTextMuted, alpha);
        const EXARGB textColor = fadeColor(selected ? kPrimary : kTextBody, alpha);
        constexpr int navIconSize = 26;
        if (compact) {
            Icon(canvas, item.icon, rc.left + (rc.right - rc.left - navIconSize) / 2,
                 rc.top + (rc.bottom - rc.top - navIconSize) / 2, navIconSize, iconColor);
        } else {
            Icon(canvas, item.icon, rc.left + 8, rc.top + (rc.bottom - rc.top - navIconSize) / 2, navIconSize,
                 iconColor);
            RECT label{rc.left + 38, rc.top, rc.right - 2, rc.bottom};
            Label(canvas, selected ? g_fontBodyBold : g_fontBody, textColor, item.label, label);
        }
        addHotspot(rc, action);
    };
    auto drawPlus = [&](const RECT& rc, double alpha) {
        EXARGB color = kPrimary;
        if (IsPressed(HotAction::AddDevice)) color = kPrimaryPressed;
        else if (IsHover(HotAction::AddDevice)) color = kPrimaryHover;
        const int side = std::min(rc.right - rc.left, rc.bottom - rc.top);
        FillRounded(canvas, fadeColor(color, alpha), rc, static_cast<float>(side) * 0.5f);
        constexpr int plusIconSize = 20;
        Icon(canvas, L"plus", (rc.left + rc.right - plusIconSize) / 2, (rc.top + rc.bottom - plusIconSize) / 2,
             plusIconSize, fadeColor(kWhite, alpha));
        addHotspot(rc, HotAction::AddDevice);
    };
    // 设备项：所有设备始终带浅色外框；选中时填充主题浅色底，外框保留
    auto drawDeviceItem = [&](int i, const RECT& rc, bool compact) {
        const bool selected =
            (g_page == Page::Form)
                ? (g_editIndex == i)
                : (Current().device == i && (SessionIsActive() || g_page == Page::Session));
        const bool hover = IsHover(HotAction::DeviceSidebar, i) || IsHover(HotAction::DeviceSidebarDelete, i);
        const ConnectionRecord& device = g_devices[i];
        const DeviceColorOption& color = kDeviceColors[ClampDeviceColor(device.iconColor)];
        const float pillRadius = static_cast<float>(rc.bottom - rc.top) * 0.5f;
        const EXARGB fill = selected ? color.soft : (hover ? kRowHover : kWhite);
        RoundedBox(canvas, fill, kInputBorder, rc, pillRadius);
        // 图标固定在 x=20，折叠成圆形时与圆心对齐，动画期间不发生位移
        Icon(canvas, device.icon.c_str(), 20, rc.top + 9, 22, color.main);
        const int itemW = rc.right - rc.left;
        const auto* entry = g_sessions.Find(i);
        const bool deviceConnected = entry && IsLive(*entry);
        if (deviceConnected && (compact || itemW < 180)) {
            Dot(canvas, entry->window.State() == RdpWindowState::Connected ? kSuccess : kAmber,
                rc.right - 5, rc.top + 6, 4);
        }
        const bool showMetrics = !compact && itemW >= 180 && !g_sidebarAnimating && deviceConnected;
        // 删除按钮与延时/网速指标互斥：只要设备已连接（连接中/已连接）就显示网速，不显示删除；
        // 未连接的设备条右端始终显示删除按钮。
        const bool showDelete = !showMetrics && !compact && itemW >= 150 && !g_sidebarAnimating && !deviceConnected;
        const RECT delRc{rc.right - 32, rc.top + 5, rc.right - 6, rc.bottom - 5};
        const int metricRight = rc.right - 9;
        if (showMetrics) {
            const int metricTop = rc.top + 4;
            constexpr int metricHeight = 16;
            constexpr int metricGap = 0;
            SidebarMetricLine rttLine{};
            SidebarMetricLine rateLine{};
            rttLine.icon = L"signal";
            rateLine.icon = L"transfer";
            PaintedDeviceRate metrics{entry->id, -1, -1};
            if (entry->window.HasNetworkStatus()) {
                const long rtt = entry->window.NetworkRttMs();
                metrics.rtt = rtt;
                metrics.download = entry->window.DownloadBytesPerSecond();
                rttLine.color = rtt < 0 ? kTextFaint : rtt <= 60 ? kSuccess : rtt <= 120 ? kAmber : kDanger;
                rttLine.value = rtt < 0 ? L"--" : rtt == 0 ? L"<1" : std::to_wstring(rtt);
                rttLine.unit = L"ms";
                rateLine.color = kPrimary;
                SplitTransferRate(metrics.download, rateLine.value, rateLine.unit);
            } else {
                rttLine.color = kTextFaint;
                rttLine.value = L"--";
                rateLine.color = kTextFaint;
                rateLine.value = L"--";
            }
            if (!g_overlayPainting) g_paintedStatus.devices.push_back(metrics);
            DrawSidebarMetricPair(canvas, rttLine, rateLine, metricRight, metricTop, metricHeight, metricGap);
        }
        if (!compact && itemW >= 100) {
            const int labelRight = showMetrics ? metricRight - kMetricWidth - 4 : (showDelete ? delRc.left - 4 : rc.right - 4);
            const int labelLeft = rc.left + (showMetrics ? 38 : 44);
            const int labelMaxRight = std::max<LONG>(rc.left + 62, labelRight);
            HEXFONT nameFont = selected ? g_fontBodyBold : g_fontBody;
            RECT label{labelLeft, rc.top, labelMaxRight, rc.bottom};
            if (showMetrics && MeasureTextWidth(canvas, nameFont, device.name.c_str(), rc.bottom - rc.top) > labelMaxRight - labelLeft)
                nameFont = selected ? g_fontCaptionBold : g_fontCaption;
            Label(canvas, nameFont, fadeColor(selected ? kPrimary : kTextBody, (itemW - 100) / 50.0),
                  device.name.c_str(), label, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        }
        addHotspot(rc, HotAction::DeviceSidebar, i);
        if (showMetrics && entry->window.State() == RdpWindowState::Connected) {
            auto& hits = ActiveHotspots();
            const int middle = rc.top + 20;
            hits.push_back({RECT{metricRight-kMetricWidth, rc.top+4, metricRight, middle},
                            HotAction::DeviceSidebar, i, DetailMode::Latency});
            hits.push_back({RECT{metricRight-kMetricWidth, middle, metricRight, rc.bottom-4},
                            HotAction::DeviceSidebar, i, DetailMode::Traffic});
        }
        if (showDelete) {
            const bool delHover = IsHover(HotAction::DeviceSidebarDelete, i);
            if (delHover) FillRounded(canvas, kDangerSoft, delRc, 8.0f);
            constexpr int trashSize = 18;
            Icon(canvas, L"trash", delRc.left + (delRc.right - delRc.left - trashSize) / 2,
                 delRc.top + (delRc.bottom - delRc.top - trashSize) / 2, trashSize,
                 delHover ? kDanger : kTextMuted);
            addHotspot(delRc, HotAction::DeviceSidebarDelete, i);
        }
    };

    if (animating) {
        const int listTop = 74;
        const int itemHeight = 40;
        const int stride = 60;

        // 顶部横线：在展开态长线与折叠态短横线之间过渡
        LineH(canvas, kSidebarBorder, static_cast<int>(std::lround(16 - push)),
              static_cast<int>(std::lround(kSidebarWidth - 16 - 161 * push)), 56);

        // 缩放按钮从展开位置平移到折叠位置
        drawToggle(mixRect(toggleExpanded, toggleCollapsed), L"sidebar_open", toggleColor);

        // 设备列表：外框由展开态胶囊收缩为折叠态正圆，图标位置保持不动
        const int pillLeft = static_cast<int>(std::lround(8 + 3 * push));
        const int pillRight = static_cast<int>(std::lround(216 - 165 * push));
        for (int i = g_sidebarFirst; i < static_cast<int>(g_devices.size()); ++i) {
            const int top = listTop + (i - g_sidebarFirst) * stride;
            if (top + itemHeight > listBottom) break;
            RECT rc{pillLeft, top, pillRight, top + itemHeight};
            drawDeviceItem(i, rc, false);
        }

        // 底部导航以固定竖线（折叠态新增按钮左缘）作为消失线：线左侧始终留白，
        // 收起/展开时内容在该线处消失/出现；新增按钮平移到折叠位置
        auto shifted = [&](RECT r) {
            r.left += chromeDx;
            r.right += chromeDx;
            return r;
        };
        const int disappearLine = static_cast<int>(plusCollapsed.left);
        _canvas_cliprect(canvas, disappearLine, 0, visibleWidth, client.bottom);
        RECT sr = shifted(settingsExpanded);
        if (sr.right > disappearLine) drawNav(g_nav[1], HotAction::NavSettings, sr, false, 1.0);
        RECT ar = shifted(aboutExpanded);
        if (ar.right > disappearLine) drawNav(g_nav[2], HotAction::NavAbout, ar, false, 1.0);
        _canvas_resetclip(canvas);
        _canvas_cliprect(canvas, 0, 0, visibleWidth, client.bottom);
        RECT plusRc = mixRect(plusExpanded, plusCollapsed);
        if (!g_sessionFullscreen && plusRc.right > 8) drawPlus(plusRc, 1.0);
    } else {
        // 折叠 / 展开按钮
        drawToggle(collapsed ? toggleCollapsed : toggleExpanded, collapsed ? L"sidebar" : L"sidebar_open",
                   toggleColor);
        // 顶部横线：展开时位于标题下方，折叠后为缩放按钮下方的小横线
        if (collapsed) {
            LineH(canvas, kSidebarBorder, 15, 47, 56);
        } else {
            LineH(canvas, kSidebarBorder, 16, width - 16, 56);
        }

        // 设备列表：折叠时为正圆外框，展开时为胶囊，图标横坐标一致
        const int listTop = 74;
        const int itemHeight = 40;
        const int stride = 60;
        for (int i = g_sidebarFirst; i < static_cast<int>(g_devices.size()); ++i) {
            const int top = listTop + (i - g_sidebarFirst) * stride;
            if (top + itemHeight > listBottom) break;
            RECT rc = collapsed ? RECT{11, top, 51, top + itemHeight}
                                : RECT{8, top, width - 8, top + itemHeight};
            drawDeviceItem(i, rc, collapsed);
        }

        // 左下角：展开时 设置 / 关于 / 新建；折叠时仅保留新建（+）。
        // 全屏下隐藏 设置/关于，展开时同一区域改为显示全局上传/下载速度。
        if (collapsed) {
            if (!g_sessionFullscreen) drawPlus(plusCollapsed, 1.0);
            else if (SessionIsActive()) DrawSidebarGlobalRates(canvas, navTopExpanded, true);
        } else if (!g_sessionFullscreen) {
            drawNav(g_nav[1], HotAction::NavSettings, settingsExpanded, false, 1.0);
            drawNav(g_nav[2], HotAction::NavAbout, aboutExpanded, false, 1.0);
            drawPlus(plusExpanded, 1.0);
        } else if (SessionIsActive()) {
            DrawSidebarGlobalRates(canvas, navTopExpanded, false);
        }
    }
    // 全屏浮出栏、以及正在连接/已连接设备的配置页保留断开/取消按钮；
    // 已连接设备 1 时点开设备 2 的配置页不属于当前会话，不显示全屏与关闭按钮。
    const bool sidebarSessionControls =
        SessionIsActive() &&
        (g_sessionFullscreen || (g_page == Page::Form && g_editIndex >= 0 && g_editIndex == Current().device));
    if (sidebarSessionControls) {
        const RECT plus = mixRect(plusExpanded, plusCollapsed);
        const int offset = g_sessionFullscreen ? 0 : 44;
        RECT disconnect{plus.left, plus.top - offset, plus.right, plus.bottom - offset};
        if (IsHover(HotAction::SessionDisconnect)) FillRounded(canvas, kDangerSoft, disconnect, 17.0f);
        Icon(canvas, L"power", disconnect.left + 7, disconnect.top + 7, 20, kDanger);
        addHotspot(disconnect, HotAction::SessionDisconnect);
        if (Current().window.State() == RdpWindowState::Connected) {
            RECT fullscreen{disconnect.left, disconnect.top - 44, disconnect.right, disconnect.bottom - 44};
            if (IsHover(HotAction::SessionFullscreen)) FillRounded(canvas, kNeutralSoft, fullscreen, 17.0f);
            Icon(canvas, g_sessionFullscreen ? L"fullscreen_exit" : L"fullscreen", fullscreen.left + 7,
                 fullscreen.top + 7, 20, kTextMuted);
            addHotspot(fullscreen, HotAction::SessionFullscreen);
        }
    }
    if ((sidebarSessionControls || g_page == Page::Session) && Current().window.CanOpenSharedFolder()) {
        RECT folder = mixRect(plusExpanded, plusCollapsed);
        // Keep a 44 px pitch above fullscreen/restore, or above Add in windowed sessions.
        OffsetRect(&folder, 0, sidebarSessionControls ? (g_sessionFullscreen ? -88 : -132) : -44);
        const bool hover = IsHover(HotAction::SessionFolder, Current().device) ||
                           IsPressed(HotAction::SessionFolder, Current().device);
        if (hover) FillRounded(canvas, kNeutralSoft, folder, 17.0f);
        Icon(canvas, L"folder", folder.left + 7, folder.top + 7, 20, hover ? kPrimary : kTextMuted);
        addHotspot(folder, HotAction::SessionFolder, Current().device);
    }
    if (animating) _canvas_resetclip(canvas);
}

void DrawWindowButtons(HEXCANVAS canvas, const RECT& client, HWND hWnd) {
    // 全局限制在顶部 30px 区域内，整体上移并收紧热区，避免越过顶部划线。
    RECT closeRc = WindowControlBounds(client.right, 0);
    const bool closeHover = IsHover(HotAction::CloseWindow);
    if (closeHover) FillRounded(canvas, ExARGB(236, 241, 248, 255), closeRc, 7);
    Icon(canvas, L"close", closeRc.left + 6, closeRc.top + 6, 14, closeHover ? kTextTitle : kTextMuted);
    AddHotspot(closeRc, HotAction::CloseWindow);

    RECT maxRc = WindowControlBounds(client.right, 1);
    const bool maxHover = IsHover(HotAction::MaximizeWindow);
    if (maxHover) FillRounded(canvas, ExARGB(236, 241, 248, 255), maxRc, 7);
    const bool zoomed = hWnd && IsZoomed(hWnd);
    Icon(canvas, zoomed ? L"restore" : L"maximize", maxRc.left + 6, maxRc.top + 6, 14,
         maxHover ? kTextTitle : kTextMuted);
    AddHotspot(maxRc, HotAction::MaximizeWindow);

    RECT minRc = WindowControlBounds(client.right, 2);
    const bool minHover = IsHover(HotAction::MinimizeWindow);
    if (minHover) FillRounded(canvas, ExARGB(236, 241, 248, 255), minRc, 7);
    Icon(canvas, L"minimize", minRc.left + 6, minRc.top + 6, 14, minHover ? kTextTitle : kTextMuted);
    AddHotspot(minRc, HotAction::MinimizeWindow);
}

// ---------------------------------------------------------------------------
// 页面：远程设备
// ---------------------------------------------------------------------------
bool SessionIsActive() {
    return IsLive(Current());
}

void DrawEmptyDevices(HEXCANVAS canvas, const RECT& card) {
    RECT area = card;
    const int cx = (area.left + area.right) / 2;
    const int cy = (area.top + area.bottom) / 2;
    Dot(canvas, kPrimarySoft, cx, cy - 60, 44);
    Icon(canvas, L"remote", cx - 20, cy - 80, 40, kPrimary);
    RECT title{cx - 220, cy + 4, cx + 220, cy + 30};
    Label(canvas, g_fontSection, kTextTitle, L"还没有远程设备", title, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    RECT hint{cx - 240, cy + 36, cx + 240, cy + 60};
    Label(canvas, g_fontBody, kTextMuted, L"点击左下角「+」，添加你的第一台主机", hint,
          DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

void DrawDeviceRow(HEXCANVAS canvas, const RECT& row, const ConnectionRecord& device, int index) {
    const bool hovered = ((g_hoverAction == HotAction::DeviceConnect || g_hoverAction == HotAction::DeviceEdit ||
                           g_hoverAction == HotAction::DeviceDelete) &&
                          g_hoverIndex == index);
    FillRounded(canvas, hovered ? kRowHover : kRowBg, row, 10);

    const int cy = (row.top + row.bottom) / 2;
    const DeviceColorOption& color = kDeviceColors[ClampDeviceColor(device.iconColor)];
    RECT tile{row.left + 16, cy - 22, row.left + 60, cy + 22};
    FillRounded(canvas, color.soft, tile, 10);
    Icon(canvas, device.icon.c_str(), tile.left + 11, tile.top + 11, 22, color.main);

    const int textLeft = row.left + 74;
    const int buttonsLeft = row.right - 16 - 76 - 8 - 34 - 6 - 34;
    RECT nameRc{textLeft, cy - 23, buttonsLeft - 12, cy + 1};
    Label(canvas, g_fontBodyBold, kTextTitle, device.name.c_str(), nameRc,
          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    const std::wstring endpoint = device.host.empty() ? L"未设置地址" : device.host + L":" + device.port;
    std::wstring sub = endpoint;
    if (!device.username.empty()) sub += L"  ·  " + device.username;
    RECT subRc{textLeft, cy + 2, buttonsLeft - 12, cy + 23};
    Label(canvas, g_fontCaption, kTextMuted, sub.c_str(), subRc,
          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

    RECT connectRc{row.right - 16 - 76, cy - 17, row.right - 16, cy + 17};
    DrawPrimaryButton(canvas, connectRc, DeviceIsActive(index) ? L"切换" : L"连接", HotAction::DeviceConnect, index);

    RECT editRc{buttonsLeft, cy - 17, buttonsLeft + 34, cy + 17};
    const bool editHover = IsHover(HotAction::DeviceEdit, index);
    if (editHover) FillRounded(canvas, ExARGB(232, 238, 249, 255), editRc, 8);
    Icon(canvas, L"edit", editRc.left + 8, editRc.top + 8, 18, editHover ? kTextTitle : kTextMuted);
    AddHotspot(editRc, HotAction::DeviceEdit, index);

    if (DeviceIsActive(index)) return;
    RECT delRc{buttonsLeft + 40, cy - 17, buttonsLeft + 74, cy + 17};
    const bool delHover = IsHover(HotAction::DeviceDelete, index);
    if (delHover) FillRounded(canvas, kDangerSoft, delRc, 8);
    Icon(canvas, L"trash", delRc.left + 8, delRc.top + 8, 18, delHover ? kDanger : kTextMuted);
    AddHotspot(delRc, HotAction::DeviceDelete, index);
}

void DrawRemotePage(HEXCANVAS canvas, const RECT& client) {
    const int left = ContentLeft();
    const int right = client.right - kContentRight;
    RECT title{left, kTitleTop, right - 120, kTitleTop + 42};
    Label(canvas, g_fontTitle, kTextTitle, L"远程设备", title);

    RECT card{left, kCardTop, right, client.bottom - kBottomMargin};
    DrawCard(canvas, card);

    int listTop = card.top + 16;
    if (SessionIsActive()) {
        RECT banner{card.left + 16, card.top + 16, card.right - 16, card.top + 64};
        FillRounded(canvas, kPrimarySoft, banner, 10);
        const bool connected = Current().window.State() == RdpWindowState::Connected;
        Dot(canvas, connected ? kSuccess : kPrimary, banner.left + 22, (banner.top + banner.bottom) / 2, 4);
        const std::wstring text = (connected ? L"已连接到  " : L"正在连接  ") + Current().title + L"  ·  " + Current().endpoint;
        RECT textRc{banner.left + 36, banner.top, banner.right - 110, banner.bottom};
        Label(canvas, g_fontBodyBold, kPrimary, text.c_str(), textRc,
          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);

        RECT enterRc{banner.right - 12 - 90, banner.top + 9, banner.right - 12, banner.top + 39};
        DrawPrimaryButton(canvas, enterRc, L"进入会话", HotAction::SessionBanner);
        listTop = banner.bottom + 12;
    }

    if (g_devices.empty()) {
        RECT emptyArea{card.left, listTop, card.right, card.bottom};
        DrawEmptyDevices(canvas, emptyArea);
        return;
    }

    const int rowHeight = 72;
    const int stride = 80;
    const int maxRows = std::max(0, (static_cast<int>(card.bottom) - 16 - listTop) / stride);
    g_remoteCapacity = std::max(1, maxRows);
    g_remoteFirst = std::clamp(g_remoteFirst, 0, std::max(0, int(g_devices.size()) - g_remoteCapacity));
    const int count = std::min<int>(static_cast<int>(g_devices.size()), maxRows);
    for (int i = 0; i < count; ++i) {
        const int top = listTop + i * stride;
        RECT row{card.left + 16, top, card.right - 16, top + rowHeight};
        DrawDeviceRow(canvas, row, g_devices[g_remoteFirst + i], g_remoteFirst + i);
    }
}

// ---------------------------------------------------------------------------
// 页面：新建 / 编辑连接
// ---------------------------------------------------------------------------


const int kFormGap = 16;
const int kFormPad = 24;
const int kFormInputH = 36;
const int kFormDescH = 68;
const int kFormRowGap = 12;
const int kFormContentOffset = 80;

struct FormLayout {
    RECT fieldsCard;
    RECT optionsArea;
    int labelX;
    int inputX;
    int inputRight;
};

RECT CurrentClientRect() {
    RECT client{};
    if (g_mainWindow) GetClientRect(g_mainWindow, &client);
    else client = RECT{0, 0, kWindowWidth, kWindowHeight};
    return client;
}

FormLayout GetFormLayout() {
    const RECT client = CurrentClientRect();
    const int left = ContentLeft();
    const int right = client.right - kContentRight;
    const int total = std::max(600, right - left);
    const int fieldsWidth = (total - kFormGap) / 2;
    FormLayout layout{};
    const int cardBottom = std::max(kCardTop + 430, static_cast<int>(client.bottom) - kBottomMargin);
    layout.fieldsCard = RECT{left, kCardTop, left + fieldsWidth, cardBottom};
    layout.optionsArea = RECT{layout.fieldsCard.right + kFormGap, kCardTop, right, cardBottom};
    layout.labelX = layout.fieldsCard.left + kFormPad;
    layout.inputX = layout.labelX + 70;
    layout.inputRight = layout.fieldsCard.right - kFormPad;
    return layout;
}

bool FormFieldVisible(int index) {
    if (index == kFieldPassword) return ClampAuthMode(g_authMode) == 0;
    if (index == kFieldHash) return ClampAuthMode(g_authMode) == 2;
    return true;
}

int FormFieldHeight(int index) { return index == kFieldDesc ? kFormDescH : kFormInputH; }

RECT FormFieldRect(int index) {
    const FormLayout layout = GetFormLayout();
    int top = layout.fieldsCard.top + kFormContentOffset;
    for (int i = 0; i < index; ++i) {
        if (FormFieldVisible(i)) top += FormFieldHeight(i) + kFormRowGap;
    }
    return RECT{layout.inputX, top, layout.inputRight, top + FormFieldHeight(index)};
}

RECT FormEditRect(int index) { return FormFieldRect(index); }

RECT FormEditControlRect(int index) {
    RECT rc = FormEditRect(index);
    if (index == kFieldPassword) rc.right -= 42;
    return rc;
}

int FieldMaxUnits(int index) {
    if (index == kFieldName) return kNameMaxUnits;
    if (index == kFieldDesc) return kDescMaxUnits;
    return 0;
}

const wchar_t* const kFieldLabels[kFieldCount] = {
    L"名称", L"地址", L"账号", L"密码", L"NTLM Hash", L"描述"};
const wchar_t* const kFieldPlaceholders[kFieldCount] = {
    L"设备名称（可选）",
    L"主机名或 IP:端口",
    L"用户名或邮箱",
    L"登录密码",
    L"32 位十六进制值",
    L"备注信息（可选）",
};

HEXOBJ CreateFormEdit(int index, const std::wstring& value, DWORD style) {
    const RECT field = FormEditControlRect(index);
    RECT edit{field.left + 12, field.top + 2, field.right - 12, field.bottom - 2};
    HEXOBJ handle = Ex_ObjCreateEx(
        OBJECT_STYLE_EX_CUSTOMDRAW | OBJECT_STYLE_EX_COMPOSITED | OBJECT_STYLE_EX_FOCUSABLE |
            OBJECT_STYLE_EX_TABSTOP,
        L"Edit", value.c_str(), OBJECT_STYLE_VISIBLE | style, edit.left, edit.top, edit.right - edit.left,
        edit.bottom - edit.top, g_exDui, 2000 + index, -1, 0, 0, 0);
    if (!handle) return 0;
    Ex_ObjSetFontFromFamily(handle, kFontFamily, kBodySize, FONT_STYLE_DEFAULT, TRUE);
    Ex_ObjSetColor(handle, COLOR_EX_TEXT_NORMAL, kTextBody, TRUE);
    Ex_ObjSetColor(handle, COLOR_EX_EDIT_CARET, kPrimary, TRUE);
    if (kFieldPlaceholders[index][0]) {
        Ex_ObjSendMessage(handle, EDIT_MESSAGE_SETCUEBANNER, static_cast<WPARAM>(kTextFaint),
                          reinterpret_cast<LPARAM>(kFieldPlaceholders[index]));
    }
    return handle;
}

LRESULT CALLBACK OnEditFocusEvent(HEXOBJ hObj, INT nID, INT nCode, WPARAM wParam, LPARAM lParam) {
    (void)nID;
    (void)wParam;
    (void)lParam;
    int index = -1;
    for (int i = 0; i < kFieldCount; ++i) {
        if (g_edits[i] == hObj) {
            index = i;
            break;
        }
    }
    if (index < 0) return 0;
    if (nCode == NM_SETFOCUS) g_formFocus = index;
    else if (nCode == NM_KILLFOCUS && g_formFocus == index) g_formFocus = -1;
    if (g_mainWindow) PostMessageW(g_mainWindow, kMsgRefresh, 0, 0);
    return 0;
}

LRESULT CALLBACK OnEditChangeEvent(HEXOBJ hObj, INT nID, INT nCode, WPARAM wParam, LPARAM lParam);

void DestroyFormEditors() {
    g_picker = {};
    if (g_qualityDrag) {
        g_qualityDrag = false;
        if (GetCapture() == g_mainWindow) ReleaseCapture();
    }
    for (int i = 0; i < kFieldCount; ++i) {
        if (g_edits[i]) {
            Ex_ObjDestroy(g_edits[i]);
            g_edits[i] = 0;
        }
    }
    g_formFocus = -1;
    // Visibility is temporary. Closing or leaving the form always returns the
    // password to its hidden state before the next form is opened.
    g_formPasswordVisible = false;
}

void LayoutFormEditors() {
    for (int i = 0; i < kFieldCount; ++i) {
        if (!g_edits[i]) continue;
        if (g_picker.open || !FormFieldVisible(i)) {
            Ex_ObjShow(g_edits[i], FALSE);
            continue;
        }
        const RECT field = FormEditControlRect(i);
        RECT edit{field.left + 12, field.top + 2, field.right - 12, field.bottom - 2};
        Ex_ObjSetPos(g_edits[i], 0, edit.left, edit.top, edit.right - edit.left, edit.bottom - edit.top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        Ex_ObjShow(g_edits[i], TRUE);
    }
}

void CreateFormEditors() {
    DestroyFormEditors();
    const ConnectionRecord* record = nullptr;
    if (g_editIndex >= 0 && g_editIndex < static_cast<int>(g_devices.size())) record = &g_devices[g_editIndex];
    std::wstring values[kFieldCount];
    if (record) {
        values[kFieldName] = ClampTextUnits(record->name, kNameMaxUnits);
        values[kFieldHost] = record->host;
        const std::wstring port = Trim(record->port);
        if (!record->host.empty() && !port.empty()) values[kFieldHost] += L":" + port;
        values[kFieldDesc] = ClampTextUnits(record->description, kDescMaxUnits);
        values[kFieldUser] = record->username;
        values[kFieldPassword] = record->password;
        values[kFieldHash] = record->restrictedAdminHash;
    }
    for (int i = 0; i < kFieldCount; ++i) {
        DWORD style = ((i == kFieldPassword && !g_formPasswordVisible) || i == kFieldHash)
                          ? EDIT_STYLE_USEPASSWORD
                          : 0;
        style |= EDIT_STYLE_SHOWTIPSALWAYS;
        g_edits[i] = CreateFormEdit(i, values[i], style);
        if (FieldMaxUnits(i)) g_lastValidText[i] = values[i];
    }
    for (int i = 0; i < kFieldCount; ++i) {
        if (!g_edits[i]) continue;
        Ex_ObjHandleEvent(g_edits[i], NM_SETFOCUS, OnEditFocusEvent);
        Ex_ObjHandleEvent(g_edits[i], NM_KILLFOCUS, OnEditFocusEvent);
        Ex_ObjHandleEvent(g_edits[i], EN_CHANGE, OnEditChangeEvent);
    }
    g_formFocus = -1;
    LayoutFormEditors();
}

std::wstring ReadEditorRaw(HEXOBJ editor) {
    if (!editor) return {};
    const size_t length = Ex_ObjGetTextLength(editor);
    std::wstring buffer(length + 2, L'\0');
    Ex_ObjGetText(editor, buffer.data(), buffer.size());
    return std::wstring(buffer.c_str());
}

// ExDUIR 密码模式 Edit 在开启 TXTBIT_USEPASSWORD 时 WM_GETTEXT 返回的是掩码字符（U+25CF），
// 直接读取会把掩码当成密码写回设备记录。读取前临时关闭密码模式，读完立即恢复。
std::wstring ReadMaskedEditorRaw(HEXOBJ editor, bool masked) {
    if (!editor) return {};
    if (masked) Ex_ObjSendMessage(editor, kEditSetPasswordMode, FALSE, 0);
    std::wstring value = ReadEditorRaw(editor);
    if (masked) Ex_ObjSendMessage(editor, kEditSetPasswordMode, TRUE, 0);
    return value;
}

std::wstring ReadEditor(HEXOBJ editor) {
    return Trim(ReadEditorRaw(editor));
}

bool SplitEndpoint(std::wstring& host, std::wstring& port);

void SyncFormToRecord(bool save) {
    if (g_page != Page::Form) return;
    if (g_editIndex < 0 || g_editIndex >= static_cast<int>(g_devices.size())) return;
    if (!g_edits[kFieldHost]) return;
    ConnectionRecord& record = g_devices[g_editIndex];
    const std::wstring name = Trim(ReadEditor(g_edits[kFieldName]));
    const std::wstring rawHost = Trim(ReadEditor(g_edits[kFieldHost]));
    std::wstring host = rawHost;
    std::wstring inlinePort;
    std::wstring port;
    if (SplitEndpoint(host, inlinePort)) {
        port = inlinePort.empty() ? L"3389" : inlinePort;
    } else {
        host = rawHost;
        port = Trim(record.port).empty() ? L"3389" : Trim(record.port);
    }

    const std::wstring displayName = name.empty() ? (host.empty() ? L"新设备" : host) : name;
    record.name = ClampTextUnits(displayName, kNameMaxUnits);
    record.host = host;
    record.port = port;
    record.description = ClampTextUnits(Trim(ReadEditor(g_edits[kFieldDesc])), kDescMaxUnits);
    record.username = Trim(ReadEditor(g_edits[kFieldUser]));
    const std::wstring password = ReadMaskedEditorRaw(g_edits[kFieldPassword], !g_formPasswordVisible);
    if (password != record.password) {
        record.password = password;
        record.passwordCipher.clear();
    }
    record.domain.clear();
    const std::wstring hash = Trim(ReadMaskedEditorRaw(g_edits[kFieldHash], true));
    if (hash != record.restrictedAdminHash) {
        record.restrictedAdminHash = hash;
        record.restrictedAdminHashCipher.clear();
    }
    record.authMode = ClampAuthMode(g_authMode);
    record.credentialStorage = 0;
    record.blankPasswordConfirmed = ClampAuthMode(g_authMode) == 1;
    record.enableNla = g_security != 2 || g_authMode != 0;
    record.transportMode = ClampTransport(g_transportMode);
    record.graphicsMode = ClampGraphicsMode(g_graphicsMode);
    record.colorDepth = 0;
    g_form.Apply(record);
    if (save) SaveDevices();
}

void FlushFormEdits() {
    if (g_page != Page::Form || g_editIndex < 0 || g_editIndex >= static_cast<int>(g_devices.size())) return;
    SyncFormToRecord(true);
    if (g_mainWindow) KillTimer(g_mainWindow, kFormSaveTimerId);
    g_formDirty = false;
}

LRESULT CALLBACK OnEditChangeEvent(HEXOBJ hObj, INT nID, INT nCode, WPARAM wParam, LPARAM lParam) {
    (void)nID;
    (void)nCode;
    (void)wParam;
    (void)lParam;
    if (g_page != Page::Form) return 0;
    if (g_restoringEdit) return 0;
    int index = 0;
    while (index < kFieldCount && g_edits[index] != hObj) ++index;
    if (index == kFieldCount) return 0;
    if (const int limit = FieldMaxUnits(index)) {
        auto& previous = g_lastValidText[index];
        const auto raw = ReadEditorRaw(hObj);
        DWORD end = static_cast<DWORD>(raw.size());
        Ex_ObjSendMessage(hObj, EM_GETSEL, 0, reinterpret_cast<LPARAM>(&end));
        size_t caret = end;
        const auto accepted = LimitDeviceEdit(previous, raw, caret, limit);
        if (accepted != raw) {
            g_restoringEdit = true;
            Ex_ObjSetText(hObj, accepted.c_str(), TRUE);
            Ex_ObjSendMessage(hObj, EM_SETSEL, caret, caret);
            g_restoringEdit = false;
        }
        if (previous == accepted) return 0;
        previous = accepted;
    }
    if (!g_formError.empty()) g_formError.clear();
    SyncFormToRecord(false);
    g_formDirty = true;
    if (g_mainWindow) {
        SetTimer(g_mainWindow, kFormSaveTimerId, 450, nullptr);
        PostMessageW(g_mainWindow, kMsgRefresh, 0, 0);
    }
    return 0;
}

void DrawChipGroup(HEXCANVAS canvas, const RECT& area, const wchar_t* const* names, int count, int selected,
                   HotAction action, int actionBase = 0, bool tiny = false, bool enabled = true) {
    const int gap = tiny ? 4 : 6;
    const int cellW = ((area.right - area.left) - gap * (count - 1)) / count;
    for (int i = 0; i < count; ++i) {
        RECT rc{area.left + i * (cellW + gap), area.top, area.left + i * (cellW + gap) + cellW, area.bottom};
        const bool active = selected == i;
        const bool hover = enabled && IsHover(action, actionBase + i);
        if (!enabled) {
            RoundedBox(canvas, active ? kDisabledOnBg : kDisabledBg, kDisabledBorder, rc, tiny ? 7.0f : 9.0f);
            Label(canvas, g_fontCaption, active ? kDisabledOnText : kDisabledText, names[i], rc,
                  DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            continue;
        }
        if (active) FillRounded(canvas, kPrimary, rc, tiny ? 7 : 9);
        else RoundedBox(canvas, hover ? kRowHover : kWhite, hover ? kPrimary : kInputBorder, rc, tiny ? 7.0f : 9.0f);
        Label(canvas, active ? g_fontCaptionBold : g_fontCaption, active ? kWhite : kTextBody, names[i], rc,
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        AddHotspot(rc, action, actionBase + i);
    }
}

SIZE RequestedDesktop(bool adaptive, int index, const RECT& client) {
    const auto& fixed = kResolutions[ClampResolutionIndex(index)];
    SIZE size{fixed.width, fixed.height};
    if (adaptive) {
        MONITORINFO info{};
        info.cbSize = sizeof(info);
        if (GetMonitorInfoW(MonitorFromWindow(g_mainWindow, MONITOR_DEFAULTTONEAREST), &info)) {
            size = {info.rcMonitor.right - info.rcMonitor.left, info.rcMonitor.bottom - info.rcMonitor.top};
        } else size = {GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    } else if (!fixed.width) {
        // The sidebar collapses when the first remote frame arrives.
        const RECT view = DesktopViewport(client, kSidebarCollapsedWidth, g_sessionFullscreen);
        size = {view.right - view.left, view.bottom - view.top};
    }
    return {std::max(640L, size.cx), std::max(360L, size.cy)};
}

std::wstring FolderSuffix(HEXCANVAS canvas, const std::wstring& path, int width) {
    auto fits = [&](const std::wstring& value) {
        return MeasureTextWidth(canvas, g_fontCaption, value.c_str(), 32) + 2 <= width;
    };
    if (fits(path)) return path;
    size_t lo = 0, hi = path.size();
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (fits(L"…" + path.substr(mid))) hi = mid;
        else lo = mid + 1;
    }
    if (lo < path.size() && IS_LOW_SURROGATE(path[lo])) ++lo;
    return L"…" + path.substr(lo);
}

void DrawFormPage(HEXCANVAS canvas, const RECT& client) {
    const int left = ContentLeft();
    const int right = client.right - kContentRight;
    RECT title{left, kTitleTop, right - 240, kTitleTop + 42};
    Label(canvas, g_fontTitle, kTextTitle, L"设备配置", title);
    if (g_editIndex == Current().device && !Current().status.empty()) {
        std::wstring status = Current().status;
        const bool connecting = Current().starting || Current().window.State() == RdpWindowState::Connecting;
        if (connecting) status += std::wstring(g_dotsPhase + 1, L'.');
        RECT statusRect{left + 130, kTitleTop + 5, right - 100, kTitleTop + 37};
        Label(canvas, g_fontCaption, Current().window.State() == RdpWindowState::Failed ? kDanger : kTextMuted,
              status.c_str(), statusRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }

    const FormLayout layout = GetFormLayout();

    // 左侧：基础信息与账号密码输入
    DrawCard(canvas, layout.fieldsCard);
    RECT leftHead{layout.labelX, layout.fieldsCard.top + 12, layout.fieldsCard.right - kFormPad,
                  layout.fieldsCard.top + 48};


    // 设备图标与颜色：标题行右侧两个触发按钮，点击后向左展开选项，另一个按钮临时隐藏
    const DeviceColorOption& iconColor = kDeviceColors[ClampDeviceColor(g_form.iconColor)];
    const int pickTop = layout.fieldsCard.top + 14;
    const int pickSize = 32;
    RECT colorBtn{layout.fieldsCard.right - kFormPad - pickSize, pickTop,
                  layout.fieldsCard.right - kFormPad, pickTop + pickSize};
    RECT iconBtn{colorBtn.left - 8 - pickSize, pickTop, colorBtn.left - 8, pickTop + pickSize};

    auto drawPickTrigger = [&](const RECT& rc, bool active, bool hover, HotAction action, const wchar_t* iconKey,
                               bool swatch, bool clickable) {
        const int cx = (rc.left + rc.right) / 2;
        const int cy = (rc.top + rc.bottom) / 2;
        const int radius = pickSize / 2;
        CircleBox(canvas, active ? iconColor.soft : (hover ? kRowHover : kWhite),
                  active ? iconColor.main : (hover ? kPrimary : kInputBorder), cx, cy, radius);
        if (swatch) {
            Dot(canvas, iconColor.main, cx, cy, 8);
        } else {
            const int iconSize = 18;
            Icon(canvas, iconKey, cx - iconSize / 2, cy - iconSize / 2, iconSize, iconColor.main);
        }
        if (clickable) AddHotspot(rc, action);
    };

    auto pickBarRect = [&](const RECT& anchor, int count) {
        const int cell = 24;
        const int gap = 4;
        const int pad = 4;
        const int barW = count * cell + (count - 1) * gap + pad * 2;
        return RECT{anchor.left - 8 - barW, pickTop, anchor.left - 8, pickTop + pickSize};
    };
    const double pickAnim = std::clamp(g_formPickerAnim, 0.0, 1.0);
    const int barLeft = g_formPicker == FormPicker::Icon ? pickBarRect(iconBtn, kDeviceIconCount).left
                      : g_formPicker == FormPicker::Color ? pickBarRect(colorBtn, kDeviceColorCount).left
                      : iconBtn.left;
    if (barLeft >= leftHead.left + 82 || pickAnim < 0.01)
        Label(canvas, g_fontSectionBig, kTextTitle, L"连接信息", leftHead);
    auto drawPickBarPill = [&](const RECT& bar) {
        const int revealW = static_cast<int>(std::lround((bar.right - bar.left) * pickAnim));
        if (revealW <= 0) return 0;
        RECT visible{bar.right - revealW, bar.top, bar.right, bar.bottom};
        const float radius = static_cast<float>(std::min<int>(pickSize / 2, std::max(1, revealW / 2)));
        RoundedBox(canvas, kWhite, kInputBorder, visible, radius);
        _canvas_cliprect(canvas, visible.left, visible.top, visible.right, visible.bottom);
        return revealW;
    };

    if (g_formPicker == FormPicker::Icon) {
        drawPickTrigger(colorBtn, false, IsHover(HotAction::FormColorToggle), HotAction::FormColorToggle, L"", true,
                        true);
        drawPickTrigger(iconBtn, true, false, HotAction::FormIconToggle, g_form.icon.c_str(), false, true);
        const RECT bar = pickBarRect(iconBtn, kDeviceIconCount);
        if (const int reveal = drawPickBarPill(bar); reveal > 0) {
            for (int i = 0; i < kDeviceIconCount; ++i) {
                RECT rc{bar.left + 4 + i * 28, pickTop + 4, bar.left + 4 + i * 28 + 24, pickTop + 28};
                if (rc.right <= bar.right - reveal) continue;
                const bool visible = g_formPickerAnimTarget && rc.left >= bar.right - reveal;
                const bool hover = visible && IsHover(HotAction::FormIcon, i);
                const int iconSize = hover ? 20 : 18;
                Icon(canvas, kDeviceIcons[i].key, rc.left + (24 - iconSize) / 2, rc.top + (24 - iconSize) / 2,
                     iconSize, hover ? kPrimary : kTextMuted);
                if (visible) AddHotspot(rc, HotAction::FormIcon, i);
            }
            _canvas_resetclip(canvas);
        }
    } else if (g_formPicker == FormPicker::Color) {
        // 颜色条向左展开，盖住左侧的图标触发按钮
        drawPickTrigger(iconBtn, false, false, HotAction::FormIconToggle, g_form.icon.c_str(), false, false);
        drawPickTrigger(colorBtn, true, false, HotAction::FormColorToggle, L"", true, true);
        const RECT bar = pickBarRect(colorBtn, kDeviceColorCount);
        if (const int reveal = drawPickBarPill(bar); reveal > 0) {
            for (int i = 0; i < kDeviceColorCount; ++i) {
                RECT rc{bar.left + 4 + i * 28, pickTop + 4, bar.left + 4 + i * 28 + 24, pickTop + 28};
                if (rc.right <= bar.right - reveal) continue;
                const bool visible = g_formPickerAnimTarget && rc.left >= bar.right - reveal;
                const bool hover = visible && IsHover(HotAction::FormColor, i);
                Dot(canvas, kDeviceColors[i].main, (rc.left + rc.right) / 2, (rc.top + rc.bottom) / 2,
                    hover ? 9 : 7);
                if (visible) AddHotspot(rc, HotAction::FormColor, i);
            }
            _canvas_resetclip(canvas);
        }
    } else {
        drawPickTrigger(iconBtn, false, IsHover(HotAction::FormIconToggle), HotAction::FormIconToggle,
                        g_form.icon.c_str(), false, true);
        drawPickTrigger(colorBtn, false, IsHover(HotAction::FormColorToggle), HotAction::FormColorToggle, L"", true,
                        true);
    }

    LineH(canvas, kDivider, layout.labelX, layout.fieldsCard.right - kFormPad, layout.fieldsCard.top + 54);

    int fieldsBottom = layout.fieldsCard.top + kFormContentOffset;
    for (int i = 0; i < kFieldCount; ++i) {
        if (!FormFieldVisible(i)) continue;
        const RECT field = FormFieldRect(i);
        fieldsBottom = field.bottom;
        RECT labelRc{layout.labelX, field.top, layout.inputX - 12, field.bottom};
        Label(canvas, g_fontBody, kTextBody, kFieldLabels[i], labelRc);
        const bool tinted = (i == kFieldHost || i == kFieldUser || i == kFieldPassword);
        RoundedBoxThick(canvas, tinted ? kInputTint : kWhite, kInputBorderStrong, field, 9.0f, 1);
        if (i == kFieldPassword) {
            const RECT eyeRc{field.right - 38, field.top + 1, field.right - 1, field.bottom - 1};
            const bool hover = IsHover(HotAction::FormPasswordToggle);
            if (hover) FillRounded(canvas, kGhostHover, eyeRc, 8);
            Icon(canvas, g_formPasswordVisible ? L"eye" : L"eye-off", eyeRc.left + 9, eyeRc.top + 9, 18,
                 hover ? kTextTitle : kTextMuted);
            AddHotspot(eyeRc, HotAction::FormPasswordToggle);
        }
    }

    // 连接信息下方：单设备远程功能（勾选框）
    int iy = fieldsBottom + 18;
    LineH(canvas, kDivider, layout.labelX, layout.fieldsCard.right - kFormPad, iy);
    iy += 12;
    RECT featureTitle{layout.labelX, iy, layout.fieldsCard.right - kFormPad, iy + 18};
    Label(canvas, g_fontBodyBold, kTextTitle, L"远程功能", featureTitle);
    iy += 24;
    struct FeatureCheckRow {
        const wchar_t* label;
        int value;
        int index;
    };
    const FeatureCheckRow checks[] = {
        {L"远端音频", ResolveFeatureOverride(g_form.audioOverride, g_enableAudio) ? 1 : 0, 0},
        {L"麦克风（本机输入）", ResolveFeatureOverride(g_form.micOverride, g_enableMic) ? 1 : 0, 1},
        {L"剪贴板同步（文本和文件）", ResolveFeatureOverride(g_form.clipboardOverride, g_enableClipboard) ? 1 : 0, 2},
    };
    for (const auto& check : checks) {
        RECT row{layout.labelX, iy, layout.fieldsCard.right - kFormPad, iy + 30};
        DrawCheckRow(canvas, row, check.label, check.value != 0, HotAction::FormToggleFeature,
                     check.index);
        iy += 32;
    }

#ifdef MYRDP_USB
    const int usbRight = layout.fieldsCard.right - kFormPad;
    const RECT usbRow{layout.labelX, iy, usbRight - 116, iy + 30};
    DrawCheckRow(canvas, usbRow, L"USB 透传", g_form.usb.enabled, HotAction::FormToggleFeature, 3);
    const int portCount = [&] {
        int total = 0;
        for (size_t pos = 0; pos < g_form.usb.ports.size();) {
            const size_t end = g_form.usb.ports.find(L'#', pos);
            ++total;
            if (end == std::wstring::npos) break;
            pos = end + 1;
        }
        return total;
    }();
    const auto count = (g_form.usb.ids.size() + 1) / 10 + portCount;
    const std::wstring usbLabel = !count ? L"选择设备" : count == 1 ? (g_form.usb.ids.empty() ? g_form.usb.ports : g_form.usb.ids)
                                               : L"已选 " + std::to_wstring(count) + L" 种";
    DrawSecondaryButton(canvas, RECT{usbRight - 110, iy, usbRight, iy + 30},
                        usbLabel.c_str(), HotAction::FormPickUsb);
#endif

    // 右侧：显示与连接（合并为单页）
    DrawCard(canvas, layout.optionsArea);
    const int optLeft = layout.optionsArea.left + kFormPad;
    const int optRight = layout.optionsArea.right - kFormPad;
    RECT rightHead{optLeft, layout.optionsArea.top + 12, optRight, layout.optionsArea.top + 48};
    Label(canvas, g_fontSectionBig, kTextTitle, L"显示与连接", rightHead);
    LineH(canvas, kDivider, optLeft, optRight, layout.optionsArea.top + 54);

    const int l = optLeft + 12, r = optRight - 12;
    const int top = layout.optionsArea.top + 72;
    const bool custom = g_form.quality == 3;
    const int gap = 12;
    const int switchH = 48;
    const int resH = switchH + (g_form.adaptive ? 0 : 100);
    const int available = layout.optionsArea.bottom - 14 - top - resH - switchH - gap * 2;
    const int step = std::clamp((available - 104) / 5, 34, 46);
    const int qHeight = custom ? 104 + 5 * step : 122;
    auto section = [&](int y, int h) {
        RoundedBox(canvas, kSectionBg, kSectionBorder, {optLeft, y, optRight, y+h}, 12);
    };
    auto toggle = [&](int center, const wchar_t* title, bool on, HotAction action, bool bold) {
        Label(canvas, bold ? g_fontBodyBold : g_fontBody, bold ? kTextTitle : kTextBody,
              title, {l, center-15, r-46, center+15});
        AddHotspot({l, center-16, r-46, center+16}, action);
        DrawToggle(canvas, {r-44, center-12, r, center+12}, on, action);
    };

    section(top, qHeight);
    RdpCustomQuality options;
    options.colorDepth = g_form.customDepth;
    options.maxFps = g_form.customFps;
    const auto profile = MakeDisplayOptions(static_cast<QualityPreset>(g_form.quality), 1920, 1080, options);
    const auto summary = std::to_wstring(profile.maxFps) + L" FPS  ·  " +
                         std::to_wstring(profile.colorDepth) + L" 位";
    Label(canvas, g_fontSectionBig, kTextTitle, L"画质", {l, top+10, l+48, top+40});
    Label(canvas, g_fontCaptionBold, kTextMuted, summary.c_str(), {l+48, top+10, r, top+40},
          DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    const wchar_t* names[] = {L"省流量", L"平衡", L"清晰", L"自定义"};
    g_qualityTrack = {l, top+48, r, top+86};
    RoundedBox(canvas, kWhite, kInputBorder, g_qualityTrack, 11);
    for (int i = 0; i < 4; ++i) {
        const RECT cell{l+(r-l)*i/4, top+48, l+(r-l)*(i+1)/4, top+86};
        const bool selected = g_form.quality == i;
        if (selected || IsHover(HotAction::FormQuality, i)) {
            RECT fill = cell;
            InflateRect(&fill, -3, -3);
            FillRounded(canvas, selected ? kPrimary : kPrimarySoft, fill, 8);
        }
        const auto font = r-l >= 256 ? (selected ? g_fontBodyBold : g_fontBody)
                                     : (selected ? g_fontCaptionBold : g_fontCaption);
        Label(canvas, font, selected ? kWhite : kTextBody, names[i], cell, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        AddHotspot(cell, HotAction::FormQuality, i);
    }
    if (!custom) {
        const std::wstring details = std::wstring(profile.disableWallpaper ? L"关闭壁纸" : L"保留壁纸") +
            (profile.disableFontSmoothing ? L"  ·  关闭平滑" : L"  ·  字体平滑") +
            (profile.disableAnimations ? L"  ·  关闭动画" : L"  ·  窗口动画");
        Label(canvas, g_fontCaption, kTextMuted, details.c_str(), {l, top+91, r, top+115});
    } else {
        const int cy = top + 99 + step/2;
        const int values = l + std::clamp((r-l)/3, 76, 110);
        const wchar_t* fps[] = {L"15", L"30", L"60"};
        const wchar_t* depths[] = {L"16 位", L"24 位", L"32 位"};
        Label(canvas, g_fontBody, kTextBody, L"帧率上限", {l, cy-14, values, cy+14});
        DrawChipGroup(canvas, {values, cy-13, r, cy+13}, fps, 3,
                      g_form.customFps == 15 ? 0 : g_form.customFps == 60 ? 2 : 1, HotAction::FormCustomFps);
        Label(canvas, g_fontBody, kTextBody, L"请求色深", {l, cy+step-14, values, cy+step+14});
        DrawChipGroup(canvas, {values, cy+step-13, r, cy+step+13}, depths, 3,
                      DepthIndex(g_form.customDepth), HotAction::FormCustomDepth);
        toggle(cy+2*step, L"保留壁纸", g_form.customWallpaper, HotAction::FormCustomWallpaper, false);
        toggle(cy+3*step, L"字体平滑", g_form.customFontSmoothing, HotAction::FormCustomFontSmoothing, false);
        toggle(cy+4*step, L"窗口动画", g_form.customAnimations, HotAction::FormCustomAnimations, false);
    }

    const int ry = top + qHeight + gap;
    section(ry, resH);
    toggle(ry+24, L"自适应分辨率", g_form.adaptive, HotAction::FormToggleAdaptive, true);
    const int selected = ClampResolutionIndex(g_form.fixedResolution);
    if (g_form.adaptive || !kResolutions[selected].width) {
        const auto size = RequestedDesktop(g_form.adaptive, selected, client);
        const auto value = std::to_wstring(size.cx) + L"×" + std::to_wstring(size.cy);
        Label(canvas, g_fontCaption, kTextMuted, value.c_str(), {l+100, ry+8, r-54, ry+40},
              DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }
    if (!g_form.adaptive) {
        for (int row = 0; row < 3; ++row) {
            const int offset = row * 3;
            const wchar_t* sizes[] = {kResolutions[offset].label, kResolutions[offset+1].label,
                kResolutions[offset+2].label};
            const int y = ry+44+row*32;
            DrawChipGroup(canvas, {l, y, r, y+26}, sizes, 3, selected-offset, HotAction::FormFixedResolution, offset);
        }
    }
    const int sy = ry + resH + gap;
    section(sy, switchH);
    toggle(sy+24, L"文件共享", g_form.drives, HotAction::FormToggleDrives, true);
    if (g_form.drives) {
        RECT area{l+70, sy+8, r-54, sy+40};
        auto folder = FolderSuffix(canvas, g_sharedFolder.empty() ? L"未选择文件夹" : g_sharedFolder,
                                   area.right - area.left);
        Label(canvas, g_fontCaption, kTextMuted, folder.c_str(), area,
              DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
    }

    // 底部错误提示固定在左侧连接信息卡片底部，避免与右侧分区卡片重叠
    if (!g_formError.empty()) {
        const int errorTop = layout.fieldsCard.bottom - 42;
        Icon(canvas, L"alert", layout.labelX, errorTop + 3, 16, kDanger);
        RECT errorRc{layout.labelX + 22, errorTop, layout.fieldsCard.right - kFormPad, errorTop + 28};
        Label(canvas, g_fontCaption, kDanger, g_formError.c_str(), errorRc);
    }
}

// ---------------------------------------------------------------------------
// 页面：远程会话
// ---------------------------------------------------------------------------
RECT SessionBodyRect(const RECT& client) {
    return DesktopViewport(client, SidebarWidth(), g_sessionFullscreen);
}

RECT SessionBodyRect() {
    RECT client{};
    if (g_mainWindow) GetClientRect(g_mainWindow, &client);
    else client = RECT{0, 0, kWindowWidth, kWindowHeight};
    return SessionBodyRect(client);
}

void SyncSessionView();

// Keep each tag intact. On narrow headers reserve space for the address first.
void DrawSessionEndpoint(HEXCANVAS canvas, RECT area, const std::wstring& endpoint, const std::wstring& video) {
    if (area.right <= area.left) return;
    const int middle = (area.top + area.bottom) / 2;
    const int addressWidth = MeasureTextWidth(canvas, g_fontCaption, endpoint.c_str(), 24) + 2;
    const int available = area.right - area.left;
    int remaining = available - std::min(std::clamp(available - 270, 24, 112), addressWidth);
    struct Tag { std::wstring text; int width; EXARGB bg, fg; };
    Tag tags[4]{};
    int count = 0, reserved = 0;
    for (size_t start = 0; start < video.size() && count < 4;) {
        const auto end = video.find(L'-', start);
        const auto part = video.substr(start, end - start);
        int width = MeasureTextWidth(canvas, g_fontCaptionBold, part.c_str(), 20) + 12;
        // Keep the hover target stable as the frame rate changes.
        if (part.ends_with(L" FPS"))
            width = std::max(width, MeasureTextWidth(canvas, g_fontCaptionBold, L"88 FPS", 20) + 12);
        const int advance = width + (count ? 4 : 8);
        if (advance > remaining) break;
        Tag tag{part, width, kNeutralSoft, kTextMuted};
        if (part.starts_with(L"硬解")) tag = {part, width, ExARGB(220, 248, 235, 255), ExARGB(5, 108, 74, 255)};
        else if (part.starts_with(L"软解")) tag = {part, width, ExARGB(255, 241, 216, 255), ExARGB(147, 78, 9, 255)};
        else if (part.ends_with(L" FPS")) tag = {part, width, kPrimarySoft, ExARGB(30, 85, 180, 255)};
        tags[count++] = tag;
        remaining -= advance;
        reserved += advance;
        if (end == std::wstring::npos) break;
        start = end + 1;
    }
    area.right = area.left + std::min(addressWidth, available - reserved);
    Label(canvas, g_fontCaption, kTextMuted, endpoint.c_str(), area,
          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    if (!video.empty() && area.right > area.left)
        ActiveHotspots().push_back({area, HotAction::VideoDetails, -1, DetailMode::Pipeline});
    int x = area.right + 8;
    for (int i = 0; i < count; ++i) {
        const auto& tag = tags[i];
        RECT rect{x, middle - 10, x + tag.width, middle + 10};
        const auto detail = tag.text.ends_with(L" FPS") ? DetailMode::Frames : DetailMode::Decode;
        ActiveHotspots().push_back({rect, HotAction::VideoDetails, i, detail});
        FillRounded(canvas, tag.bg, rect, 6.0f);
        Label(canvas, g_fontCaptionBold, tag.fg, tag.text.c_str(), rect, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        x = rect.right + 4;
    }
}

void DrawSessionHeader(HEXCANVAS canvas, const RECT& client) {
    const int left = SidebarWidth() + 16;
    const int right = client.right - 108;
    FillBox(canvas, kWhite, RECT{SidebarWidth(), 0, client.right, 34});
    int contentRight = right;
    if (SessionIsActive()) {
        // 窗口模式：顶部右侧依次为 全局网速 / 抓手(画面超出可视区时) / 全屏 / 断开（取消）按钮。
        const RdpWindowState st = Current().window.State();
        const bool connecting = Current().starting || st == RdpWindowState::Connecting;
        const RECT actionRc{right - 96, 3, right, 31};
        DrawGhostButton(canvas, actionRc, connecting ? L"取消连接" : L"断开连接", kDanger,
                        HotAction::SessionDisconnect, 0, kDangerSoft, L"disconnect");
        const RECT fsRc{actionRc.left - 32, 3, actionRc.left - 4, 31};
        const bool fsHover = IsHover(HotAction::SessionFullscreen);
        const bool fsPressed = IsPressed(HotAction::SessionFullscreen);
        if (fsHover || fsPressed) FillRounded(canvas, kNeutralSoft, fsRc, 8.0f);
        Icon(canvas, L"fullscreen", fsRc.left + 6, fsRc.top + 6, 16,
             (fsHover || fsPressed) ? kTextTitle : kTextMuted);
        AddHotspot(fsRc, HotAction::SessionFullscreen);
        int ratesRight = fsRc.left - 10;
        // 非全屏且远程画面超出可视区时提供“抓手”按钮：开启后拖动画面查看超出部分，关闭恢复正常控制。
        if (!g_sessionFullscreen && st == RdpWindowState::Connected && Current().window.FrameExceedsViewport()) {
            const RECT grabRc{fsRc.left - 32, 3, fsRc.left - 4, 31};
            const bool panActive = Current().window.PanMode();
            const bool grabHover = IsHover(HotAction::SessionPan);
            const bool grabPressed = IsPressed(HotAction::SessionPan);
            if (panActive) FillRounded(canvas, kPrimarySoft, grabRc, 8.0f);
            else if (grabHover || grabPressed) FillRounded(canvas, kNeutralSoft, grabRc, 8.0f);
            Icon(canvas, L"grab", grabRc.left + 6, grabRc.top + 6, 16,
                 panActive ? kPrimary : ((grabHover || grabPressed) ? kTextTitle : kTextMuted));
            AddHotspot(grabRc, HotAction::SessionPan);
            ratesRight = grabRc.left - 10;
        }
        contentRight = ratesRight - left >= 575 ? DrawHeaderGlobalRates(canvas, ratesRight, 3, 28) : ratesRight;
        if (contentRight < ratesRight) contentRight -= 10;
    }
    const std::wstring title = Current().title.empty() ? L"远程会话" : Current().title;
    FLOAT textWidth = 0, textHeight = 0;
    _canvas_calctextsize(canvas, g_fontBodyBold, title.c_str(), -1, DT_SINGLELINE,
                         10000, 34, &textWidth, &textHeight);
    g_paintedStatus.video = Current().window.VideoStatus();
    const auto& video = g_paintedStatus.video;
    const int available = std::max(0, contentRight - left);
    const int titleLimit = video.empty() ? available / 2 : std::min(available / 2, std::max(64, available - 380));
    const int titleWidth = std::min(titleLimit, static_cast<int>(std::ceil(textWidth)) + 2);
    RECT titleRc{left, 0, left + titleWidth, 34};
    Label(canvas, g_fontBodyBold, kTextTitle, title.c_str(), titleRc,
          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    RECT endpointRc{titleRc.right + 12, 0, std::max<LONG>(titleRc.right + 12, contentRight), 34};
    DrawSessionEndpoint(canvas, endpointRc, Current().endpoint, video);
}

void DrawSessionErrorPanel(HEXCANVAS canvas, const RECT& client) {
    const RECT body = SessionBodyRect(client);
    const int cx = (body.left + body.right) / 2;
    const RdpWindowState st = Current().window.State();
    const bool failed = (st == RdpWindowState::Failed || st == RdpWindowState::Idle);

    const int cy = body.top + (body.bottom - body.top) / 2 - 120;
    Dot(canvas, failed ? kDangerSoft : kNeutralSoft, cx, cy, 38);
    Icon(canvas, failed ? L"alert" : L"power", cx - 19, cy - 19, 38, failed ? kDanger : kTextMuted);

    const wchar_t* title = L"连接已断开";
    if (st == RdpWindowState::Idle) title = L"无法启动远程桌面";
    else if (st == RdpWindowState::Failed) title = L"连接失败";

    RECT titleRc{body.left + 60, cy + 54, body.right - 60, cy + 84};
    Label(canvas, g_fontSection, kTextTitle, title, titleRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    RECT messageRc{body.left + 120, cy + 92, body.right - 120, cy + 148};
    Label(canvas, g_fontBody, kTextMuted, Current().status.c_str(), messageRc, DT_CENTER | DT_WORDBREAK);

    RECT endpointRc{body.left + 60, cy + 150, body.right - 60, cy + 174};
    const std::wstring target = L"目标：" + Current().endpoint;
    Label(canvas, g_fontCaption, kTextFaint, target.c_str(), endpointRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    RECT retryRc{cx - 68, cy + 202, cx + 68, cy + 242};
    DrawPrimaryButton(canvas, retryRc, L"重新连接", HotAction::SessionRetry, 0, L"refresh");
}

void DrawRoundedWindowEdges(HEXCANVAS canvas, const RECT& client);

// Apply one moving opacity mask to the background, icons and text together.
void DrawFloatingSidebar(HEXCANVAS canvas, const RECT& client) {
    auto* ctx = static_cast<ID2D1DeviceContext*>(_canvas_getcontext(canvas, CANVAS_DX_D2DCONTEXT));
    ID2D1LinearGradientBrush* mask = nullptr;
    if (ctx && g_sidebarFade > 0.0f) {
        const float width = static_cast<float>(client.right);
        const float feather = width * 0.7f;
        const float left = width - (width + feather) * g_sidebarFade;
        const D2D1_GRADIENT_STOP stops[] = {
            {0.0f, {1, 1, 1, 1}}, {1.0f, {1, 1, 1, 0}}
        };
        ID2D1GradientStopCollection* colors = nullptr;
        if (SUCCEEDED(ctx->CreateGradientStopCollection(stops, 2, &colors))) {
            ctx->CreateLinearGradientBrush(
                D2D1::LinearGradientBrushProperties({left, 0}, {left + feather, 0}), colors, &mask);
            colors->Release();
        }
    }
    if (mask) {
        auto layer = D2D1::LayerParameters1();
        layer.opacityBrush = mask;
        ctx->PushLayer(layer, nullptr);
    }
    DrawSidebar(canvas, client);
    DrawRoundedWindowEdges(canvas, client);
    if (mask) {
        ctx->PopLayer();
        mask->Release();
    }
}

void DrawOverlayContent(HEXCANVAS canvas, const RECT& client) {
    _canvas_clear(canvas, 0);
    g_overlayHotspots.clear();
    if (!g_mainWindow || g_page != Page::Session || !SessionIsActive()) return;
    g_overlayPainting = true;
    if (g_sessionFullscreen) {
        if (g_fullscreenSidebarVisible) DrawFloatingSidebar(canvas, client);
    }
    g_overlayPainting = false;
}

struct OverlayZOrderSearch {
    HWND upper;
    HWND lower;
    bool upperSeen = false;
    bool above = false;
};

BOOL CALLBACK OverlayZOrderProc(HWND hWnd, LPARAM lParam) {
    auto* ctx = reinterpret_cast<OverlayZOrderSearch*>(lParam);
    if (hWnd == ctx->upper) {
        ctx->upperSeen = true;
    } else if (hWnd == ctx->lower) {
        ctx->above = ctx->upperSeen;
        return FALSE;
    }
    return TRUE;
}

bool IsWindowAboveInZOrder(HWND upper, HWND lower) {
    if (!upper || !lower || upper == lower) return false;
    OverlayZOrderSearch ctx{upper, lower};
    // 用 EnumWindows 按顶层窗口 Z 序（从上到下）比较，避免 GW_HWNDPREV 跨拥有者窗口的差异。
    EnumWindows(OverlayZOrderProc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.above;
}

void KeepOverlayAboveSession() {
    if (snip_active()) return;
    if (!g_overlayWindow || !IsWindowVisible(g_overlayWindow) || !Current().window.IsOpen()) return;
    HWND popup = Current().window.Window();
    if (!popup || !IsWindow(popup) || !IsWindowVisible(popup)) return;
    if (IsWindowAboveInZOrder(g_overlayWindow, popup)) return;
    // 远程画面窗口被点击激活后会升到覆盖层之上。
    if (g_sessionFullscreen) {
        // 两者同处置顶带时，只有重新声明 HWND_TOPMOST 才会把覆盖层排回远程画面之上。
        SetWindowPos(g_overlayWindow, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    } else {
        // 普通层级下插到远程画面窗口正上方即可，不置顶以免盖住其它应用。
        SetWindowPos(g_overlayWindow, popup, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }
}

void RefreshOverlay() {
    if (snip_active()) return;
    if (!g_overlayWindow || !g_overlayDui) return;
    if (g_sessionFullscreen) {
        const bool topmost = (GetWindowLongPtrW(g_overlayWindow, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
        if (!topmost) {
            SetWindowPos(g_overlayWindow, HWND_TOPMOST, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        }
    }
    Ex_DUISetLong(g_overlayDui, ENGINE_LONG_CRBKG, 0);
    if (IsWindowVisible(g_overlayWindow)) {
        InvalidateRect(g_overlayWindow, nullptr, FALSE);
        UpdateWindow(g_overlayWindow);
    } else {
        // Hidden windows may have no update region. ExDUIR paints the full layered bitmap.
        SendMessageW(g_overlayWindow, WM_PAINT, 0, 0);
    }
    KeepOverlayAboveSession();
}

void CancelSidebarFade() {
    if (g_sidebarLeaveTick) KillTimer(g_mainWindow, kSidebarFadeTimerId);
    g_sidebarLeaveTick = 0;
    g_sidebarFade = 0.0f;
}

LRESULT CALLBACK OverlayWndProc(HWND, HEXDUI, INT, WPARAM, LPARAM, LRESULT*);

// Binding an ExDUIR window allocates both its display and background textures.
bool EnsureOverlayWindow(int width, int height) {
    if (g_overlayWindow) return g_overlayDui != 0;
    if (width <= 0 || height <= 0) return false;
    g_overlayWindow = Ex_WndCreate(g_mainWindow, L"Ex_DirectUI", L"", 0, 0, width, height,
                                   WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
    if (!g_overlayWindow) return false;
    g_overlayDui = Ex_DUIBindWindowEx(g_overlayWindow, 0, WINDOW_STYLE_NOSHADOW | WINDOW_STYLE_DIRECT_BACKGROUND, 0, OverlayWndProc);
    if (!g_overlayDui) {
        DestroyWindow(g_overlayWindow);
        g_overlayWindow = nullptr;
        return false;
    }
    if (auto caption = static_cast<HEXOBJ>(Ex_DUIGetLong(g_overlayDui, ENGINE_LONG_OBJCAPTION)))
        Ex_ObjShow(caption, FALSE);
    Ex_DUISetLong(g_overlayDui, ENGINE_LONG_RADIUS, 0);
    Ex_DUISetLong(g_overlayDui, ENGINE_LONG_CRBKG, 0);
    return true;
}

void SyncOverlayWindow() {
    if (snip_active()) return;
    if (!g_mainWindow) return;
    // 仅在全屏侧栏显示时合成侧栏所在的窄条区域。
    const bool show = g_page == Page::Session && SessionIsActive() && g_sessionFullscreen &&
                      g_fullscreenSidebarVisible && !IsIconic(g_mainWindow) && !g_splashActive && !g_bootAnimating &&
                      !g_confirmDisconnect;
    if (!show) {
        CancelSidebarFade();
        if (g_overlayWindow && IsWindowVisible(g_overlayWindow)) ShowWindow(g_overlayWindow, SW_HIDE);
        return;
    }
    RECT client{};
    GetClientRect(g_mainWindow, &client);
    POINT origin{0, 0};
    ClientToScreen(g_mainWindow, &origin);
    const int w = g_fullscreenSidebarExpanded ? kSidebarWidth : kSidebarCollapsedWidth;
    const int h = client.bottom - client.top;
    if (!EnsureOverlayWindow(w, h)) return;
    const bool hidden = !IsWindowVisible(g_overlayWindow);
    RECT cur{};
    GetWindowRect(g_overlayWindow, &cur);
    const bool topmost = (GetWindowLongPtrW(g_overlayWindow, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0;
    const bool sameRect = cur.left == origin.x && cur.top == origin.y && cur.right - cur.left == w &&
                          cur.bottom - cur.top == h;
    if (hidden || !sameRect || !topmost) {
        SetWindowPos(g_overlayWindow, HWND_TOPMOST, origin.x, origin.y, w, h,
                     SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }
    // Replace the previous layered bitmap before exposing the window again.
    RefreshOverlay();
    if (hidden) ShowWindow(g_overlayWindow, SW_SHOWNOACTIVATE);
}

void UpdateFullscreenOverlays(HWND hWnd) {
    if (snip_active()) return;
    // 窗口模式下同样需要周期校准 Z 序（点击远程画面会激活承载窗口）。
    KeepOverlayAboveSession();
    if (!g_sessionFullscreen || !SessionIsActive()) {
        g_fullscreenSidebarArmed = false;
        g_fullscreenEdgeDwellSince = 0;
        if (g_fullscreenSidebarVisible) {
            g_fullscreenSidebarVisible = false;
            SyncOverlayWindow();
        }
        return;
    }
    POINT pt{};
    if (!GetCursorPos(&pt)) return;
    RECT wr{};
    GetWindowRect(hWnd, &wr);
    bool changed = false;
    // 若应用失去前台（例如被其它程序激活），立即收起浮出栏，避免残留竖条挡在画面上。
    const HWND foreground = GetForegroundWindow();
    const bool oursForeground =
        !foreground || foreground == hWnd || foreground == Current().window.Window() || foreground == g_overlayWindow ||
        (Current().window.Window() && IsChild(Current().window.Window(), foreground));
    auto hideSidebar = [&]() {
        if (g_fullscreenSidebarVisible) {
            g_fullscreenSidebarVisible = false;
            g_fullscreenSidebarExpanded = false;
            g_hoverAction = HotAction::None;
            g_hoverIndex = 0;
            g_pressedAction = HotAction::None;
            g_pressedIndex = 0;
            changed = true;
        }
        g_fullscreenEdgeDwellSince = 0;
    };
    if (!PtInRect(&wr, pt) || !oursForeground) {
        g_fullscreenSidebarArmed = false;
        hideSidebar();
        if (changed) SyncOverlayWindow();
        return;
    }
    const int localX = pt.x - wr.left;
    // Brief excursions past the edge should not restart the reveal gesture.
    const int sidebarWidth = g_fullscreenSidebarExpanded ? kSidebarWidth : kSidebarCollapsedWidth;
    bool sidebarNow = g_fullscreenSidebarVisible;
    if (g_fullscreenSidebarVisible) {
        if (localX < sidebarWidth) {
            changed = g_sidebarFade > 0.0f;
            CancelSidebarFade();
        } else if (!g_sidebarLeaveTick) {
            g_sidebarLeaveTick = GetTickCount64();
            if (!SetTimer(hWnd, kSidebarFadeTimerId, kSidebarAnimIntervalMs, nullptr))
                sidebarNow = false;
        } else {
            const auto elapsed = GetTickCount64() - g_sidebarLeaveTick;
            if (elapsed >= kSidebarLeaveDelayMs + kSidebarFadeMs) {
                sidebarNow = false;
            } else if (elapsed > kSidebarLeaveDelayMs) {
                g_sidebarFade = static_cast<float>(elapsed - kSidebarLeaveDelayMs) / kSidebarFadeMs;
                RefreshOverlay();
            }
        }
        if (!sidebarNow) g_fullscreenSidebarArmed = true;
    } else if (localX > 24) {
        g_fullscreenSidebarArmed = true;
        g_fullscreenEdgeDwellSince = 0;
    } else if (localX <= 4 && g_fullscreenSidebarArmed) {
        const ULONGLONG now = GetTickCount64();
        if (g_fullscreenEdgeDwellSince == 0) {
            g_fullscreenEdgeDwellSince = now;
        } else if (now - g_fullscreenEdgeDwellSince >= 150) {
            sidebarNow = true;
            g_fullscreenEdgeDwellSince = 0;
        }
    } else {
        g_fullscreenEdgeDwellSince = 0;
    }
    if (sidebarNow != g_fullscreenSidebarVisible) {
        g_fullscreenSidebarVisible = sidebarNow;
        if (!sidebarNow) {
            g_fullscreenSidebarExpanded = false;
            g_hoverAction = HotAction::None;
            g_hoverIndex = 0;
            g_pressedAction = HotAction::None;
            g_pressedIndex = 0;
        }
        changed = true;
    }
    if (changed) SyncOverlayWindow();
}

void DrawSessionPage(HEXCANVAS canvas, const RECT& client) {
    if (g_sessionFullscreen) {
        if (!SessionIsActive()) DrawSessionErrorPanel(canvas, client);
        return;
    }
    DrawSessionHeader(canvas, client);
    if (SessionIsActive()) return;  // 远程画面由 会话窗口覆盖显示
    DrawSessionErrorPanel(canvas, client);
}

// ---------------------------------------------------------------------------
// 页面：设置
// ---------------------------------------------------------------------------
unsigned g_pickerScanSeq = 0;

struct SelectionScan {
    std::vector<UsbDeviceRow> rows;
    std::wstring error;
};

void ScanSelection(bool usb, const UsbSelection& draft, const std::wstring& folder, SelectionScan& out) {
#ifdef MYRDP_USB
    if (usb) {
        out.rows = ListUsbDevices(draft);
        return;
    }
#else
    (void)usb;
    (void)draft;
#endif
    if (folder.empty()) {
        const DWORD drives = GetLogicalDrives();
        for (int i = 0; i < 26; ++i) {
            if (!(drives & (1u << i))) continue;
            std::wstring root = L"A:\\";
            root[0] += i;
            out.rows.push_back({root, root, true});
        }
        return;
    }
    const auto base = folder + (folder.empty() || folder.back() == L'\\' ? L"" : L"\\");
    WIN32_FIND_DATAW entry{};
    const HANDLE find = FindFirstFileW((base + L"*").c_str(), &entry);
    if (find == INVALID_HANDLE_VALUE) {
        if (GetLastError() != ERROR_FILE_NOT_FOUND) out.error = L"无法读取此目录，请返回上一级";
        return;
    }
    do {
        if (!(entry.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ||
            (entry.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM)) ||
            !wcscmp(entry.cFileName, L".") || !wcscmp(entry.cFileName, L"..")) continue;
        out.rows.push_back({base + entry.cFileName, entry.cFileName, true});
    } while (FindNextFileW(find, &entry));
    FindClose(find);
    std::sort(out.rows.begin(), out.rows.end(), [](const auto& a, const auto& b) {
        return _wcsicmp(a.name.c_str(), b.name.c_str()) < 0;
    });
}

void SelectionPanel::Refresh() {
    page = wheel = 0;
    rows.clear();
    error.clear();
    scanning = true;
    const unsigned seq = ++g_pickerScanSeq;
    token = seq;
    const bool usb = this->usb;
    const UsbSelection draft = this->draft;
    const std::wstring folder = this->folder;
    auto scan = std::make_shared<SelectionScan>();
    RunOffThread([usb, draft, folder, scan] { ScanSelection(usb, draft, folder, *scan); },
                 [seq, scan] {
                     if (g_picker.token != seq) return;
                     g_picker.scanning = false;
                     g_picker.rows = std::move(scan->rows);
                     g_picker.error = std::move(scan->error);
                     g_picker.page = g_picker.wheel = 0;
                     if (g_mainWindow) PostMessageW(g_mainWindow, kMsgRefresh, 0, 0);
                 });
    if (g_mainWindow) PostMessageW(g_mainWindow, kMsgRefresh, 0, 0);
}

void DrawSettingRow(HEXCANVAS canvas, const wchar_t* title, int left, int top, int right, int rowH = 40,
                    int controlReserve = 116) {
    RECT titleRc{left, top, right - controlReserve, top + rowH};
    Label(canvas, g_fontBodyBold, kTextTitle, title, titleRc);
}

const wchar_t* AuthModeDesc(int mode) {
    if (mode == 1) return L"仅适用于允许空密码且支持受限管理的远端。";
    if (mode == 2) return L"远端需支持受限管理。请在设备中填写账号和 NTLM 哈希。";
    return L"在设备中填写账号和密码。";
}

void DrawSettingsPage(HEXCANVAS canvas, const RECT& client) {
    const int left = ContentLeft();
    const int right = client.right - kContentRight;
    RECT title{left, kTitleTop, right - 120, kTitleTop + 42};
    Label(canvas, g_fontTitle, kTextTitle, L"设置", title);

    Label(canvas, g_fontCaption, kTextMuted, g_settingsTab == 2 ? L"截图设置立即生效" : L"连接选项在下次连接时生效",
          RECT{left + 76, kTitleTop + 3, right - 88, kTitleTop + 42});

    const wchar_t* tabs[] = {L"连接与共享", L"显示与输入", L"截图"};
    DrawChipGroup(canvas, RECT{left, kCardTop, right, kCardTop+34}, tabs, 3, g_settingsTab, HotAction::SettingsTab);
    const int gap = 14, pad = 16;
    const int top = kCardTop + 48;
    const int split = left + (right - left - gap) / 2;
    auto card = [&](bool second, int offset, int height, const wchar_t* name) {
        RECT rc{second ? split + gap : left, top + offset, second ? right : split, top + offset + height};
        DrawCard(canvas, rc);
        rc.left += pad;
        rc.right -= pad;
        Label(canvas, g_fontSectionBig, kTextTitle, name, RECT{rc.left,rc.top+8,rc.right,rc.top+36});
        return rc;
    };
    auto note = [&](RECT box, int dy, const wchar_t* text) {
        Label(canvas, g_fontCaption, kTextMuted, text,
              RECT{box.left, box.top+dy, box.right, box.bottom-5}, DT_LEFT | DT_WORDBREAK);
    };
    auto caption = [&](RECT box, int dy, const wchar_t* text, bool enabled = true) {
        Label(canvas, g_fontBodyBold, enabled ? kTextBody : kDisabledText, text,
              RECT{box.left,box.top+dy,box.right,box.top+dy+21});
    };
    auto toggle = [&](RECT box, int dy, const wchar_t* text, bool on, HotAction action, bool enabled = true) {
        const int y = box.top+dy;
        Label(canvas, g_fontBodyBold, enabled ? kTextTitle : kDisabledText, text,
              RECT{box.left, y, box.right - 54, y + 28});
        if (enabled) AddHotspot(RECT{box.left,y,box.right-48,y+28}, action);
        DrawToggle(canvas, RECT{box.right-46,y+1,box.right,y+27}, on, action, enabled);
    };
    auto choices = [&](RECT box, int dy, const wchar_t* const* names, int count, int selected, HotAction action,
                       bool enabled = true) {
        DrawChipGroup(canvas, RECT{box.left,box.top+dy,box.right,box.top+dy+28}, names, count, selected, action,
                      0, false, enabled);
    };

    const bool gfx = GraphicsPolicy(g_graphicsMode, true).gfx;
    if (g_settingsTab == 2) {
        RECT capture{left, top, right, top + 138};
        DrawCard(canvas, capture);
        capture.left += pad;
        capture.right -= pad;
        const int mid = (capture.left + capture.right) / 2;
        RECT enable = capture, picker = capture;
        enable.right = mid - 20;
        picker.left = mid + 20;
        toggle(enable, 14, L"启用截图", screenshot::enabled, HotAction::ToggleScreenshot);
        toggle(picker, 14, L"屏幕吸色和放大镜", screenshot::picker, HotAction::ToggleSnipPicker);
        const auto shortcut = screenshot::Caption();
        DrawSecondaryButton(canvas, RECT{capture.right - 230, top + 49, capture.right, top + 81},
                            shortcut.c_str(), HotAction::RecordScreenshot);
        Label(canvas, g_fontCaption, kTextMuted, screenshot::recording ? L"按功能键或组合键，点击其他位置取消" :
              L"截图快捷键 · 点击右侧修改", RECT{capture.left, top + 48, capture.right - 235, top + 82});
        Label(canvas, g_fontCaption, kTextMuted, L"全屏时自动识别画面中的窗口边缘，滚轮切换范围，也可拖动框选。",
              RECT{capture.left, top + 86, capture.right, top + 133}, DT_LEFT | DT_WORDBREAK);
        RECT tools{left, top + 150, right, top + 534};
        DrawCard(canvas, tools);
        const int inset = 18;
        const int x0 = left + inset;
        const int available = right - left - 2 * inset;
        Label(canvas, g_fontSectionBig, kTextTitle, L"工具栏", RECT{x0 + 6, tools.top + 4, right, tools.top + 40});
        if (!screenshot::VisibleCount(screenshot::groups[4]))
            Label(canvas, g_fontCaption, kTextMuted, L"文件按钮已隐藏，双击选区空白处仍可复制",
                  RECT{x0 + 86, tools.top + 4, right - inset, tools.top + 40});
        constexpr int cols = 5, groupH = 24, rowH = 42, groupPad = 8;
        const int first = x0 + 74;
        const int pitch = std::min(112, (available - 74) / cols);
        int y = tools.top + 44;
        for (int g = 0; g < static_cast<int>(std::size(screenshot::groups)); ++g) {
            const auto& group = screenshot::groups[g];
            const int n = group.end - group.start;
            const int count = screenshot::VisibleCount(group);
            if (g) LineH(canvas, kDivider, x0, right - inset, y);
            y += groupPad;
            const int headY = y + (rowH - groupH) / 2;
            RECT head{x0, y, first - 6, y + rowH};
            const bool hover = IsHover(HotAction::ToggleSnipGroup, g);
            Label(canvas, g_fontBody, hover ? kTextTitle : kTextMuted, group.label,
                  RECT{x0 + 6, headY, x0 + 42, headY + groupH});
            RECT box{x0 + 44, headY + 4, x0 + 60, headY + 20};
            if (!count) RoundedBox(canvas, kWhite, hover ? kTextTitle : kTextMuted, box, 4);
            else {
                FillRounded(canvas, kPrimary, box, 4);
                if (count == n) {
                    const float x = static_cast<float>(box.left), t = static_cast<float>(box.top);
                    WithBrush(kWhite, [&](HEXBRUSH brush) {
                        _canvas_drawline(canvas, brush, x+4, t+8, x+7, t+11, 2, 0);
                        _canvas_drawline(canvas, brush, x+7, t+11, x+12, t+5, 2, 0);
                    });
                } else FillRounded(canvas, kWhite, RECT{box.left+4, headY+11, box.right-4, headY+14}, 1);
            }
            AddHotspot(head, HotAction::ToggleSnipGroup, g);
            for (int i = group.start; i < group.end; ++i) {
                const int col = (i - group.start) % cols;
                const int cy = y + (i - group.start) / cols * rowH + rowH / 2;
                const int x = first + col * pitch;
                const int end = x + 92;
                const RECT cell{x, cy - 17, end, cy + 17};
                const auto& button = screenshot::buttons[i];
                if (IsHover(HotAction::ToggleSnipButton, i)) FillRounded(canvas, kRowHover, cell, 6);
                const RECT track{end-40, cy-10, end-4, cy+10};
                Label(canvas, g_fontBody, kTextBody, button.label, RECT{x, cell.top, track.left - 8, cell.bottom},
                      DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                FillRounded(canvas, button.visible ? kPrimary : kToggleOff, track, 10);
                Dot(canvas, kWhite, button.visible ? track.right-10 : track.left+10, cy, 7);
                AddHotspot(cell, HotAction::ToggleSnipButton, i);
            }
            y += ((n + cols - 1) / cols) * rowH + groupPad;
        }
        return;
    }
    if (g_settingsTab == 0) {
        // 固定 2×2 网格：两行高度一致、行列间距固定，任何开关组合下卡片位置不变。
        const auto security = card(false, 0, 240, L"连接安全");
        const bool securityEnabled = (g_authMode == 0);
        caption(security, 44, L"登录方式");
        const wchar_t* auth[] = {L"密码", L"空密码", L"受限管理"};
        choices(security, 68, auth, kAuthCount, ClampAuthMode(g_authMode), HotAction::SetAuthMode);
        note(security, 102, AuthModeDesc(g_authMode));
        caption(security, 138, L"安全协议", securityEnabled);
        const wchar_t* securityNames[] = {L"自动", L"仅 NLA", L"仅 TLS"};
        choices(security, 162, securityNames, 3, g_security, HotAction::SetSecurity, securityEnabled);
        note(security, 198, L"密码登录可选自动、NLA 或 TLS；其他方式强制 NLA。");

        const auto network = card(true, 0, 240, L"网络传输");
        caption(network, 44, L"传输方式");
        const wchar_t* transport[] = {L"仅 TCP", L"允许 UDP"};
        choices(network, 68, transport, 2, ClampTransport(g_transportMode), HotAction::SetTransport);
        note(network, 102, g_transportMode ?
              L"为动态通道尝试建立 UDP 隧道，主连接仍使用 TCP。" : L"所有通道均使用 TCP。");
        caption(network, 138, L"TCP 保活 · 空闲探测间隔");
        const wchar_t* keep[] = {L"自动", L"30 秒", L"60 秒", L"120 秒", L"关闭"};
        choices(network, 162, keep, 5, g_keepAlive, HotAction::SetKeepAlive);
        note(network, 196, g_keepAlive == 4 ? L"不发送 TCP 保活探测。" :
              L"空闲达指定时间后探测，未收到响应时每 1 秒重试。");

        const auto general = card(false, 254, 240, L"常规");
        toggle(general, 52, L"登录 Windows 后自动启动", g_autoStart, HotAction::ToggleAutoStart);
        toggle(general, 100, L"后台暂停画面更新", g_pauseBackground, HotAction::ToggleBackground);
        note(general, 148, L"切换设备或最小化窗口时暂停远端画面更新，连接保持不断开。");

        const auto files = card(true, 254, 240, L"文件共享");
        const int shareL = files.left, shareR = files.right;
        Label(canvas, g_fontCaption, kTextMuted, L"设备开启共享后访问 \\\\tsclient\\MyRDP",
              RECT{shareL, files.top+48, shareR, files.top+70});
        const int rowTop = files.top+82, rowHeight = 36;
        const bool hasFolder = !g_sharedFolder.empty();
        RECT browseRc{shareR - 68, rowTop, shareR, rowTop + rowHeight};
        if (hasFolder) {
            RECT clearRc{shareR - 52, rowTop, shareR, rowTop + rowHeight};
            DrawGhostButton(canvas, clearRc, L"清除", kTextMuted, HotAction::ClearSharedFolder, 0, kGhostHover);
            browseRc = RECT{clearRc.left - 8 - 68, rowTop, clearRc.left - 8, rowTop + rowHeight};
        }
        RECT fieldRc{shareL, rowTop, browseRc.left - 8, rowTop + rowHeight};
        RoundedBoxThick(canvas, kWhite, kInputBorderStrong, fieldRc, 9.0f, 1);
        AddHotspot(fieldRc, HotAction::BrowseSharedFolder);
        Icon(canvas, L"folder", fieldRc.left + 11, rowTop + 10, 16, kTextMuted);
        RECT pathRc{fieldRc.left + 34, rowTop, fieldRc.right - 10, rowTop + rowHeight};
        Label(canvas, hasFolder ? g_fontBody : g_fontCaption, hasFolder ? kTextTitle : kTextFaint,
              hasFolder ? g_sharedFolder.c_str() : L"未选择文件夹", pathRc,
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        DrawSecondaryButton(canvas, browseRc, hasFolder ? L"更改" : L"浏览", HotAction::BrowseSharedFolder);
        note(files, 132, L"在设备配置中打开映射并重新连接。已开启映射的设备可按本机权限读写该目录。");
        return;
    }

    // 固定 2×2 网格（两行高度 224 / 176），删除原「性能指标」卡片；QoE 归入图形卡片。
    const auto display = card(false, 0, 224, L"图形与显示");
    caption(display, 42, L"图形管道");
    const wchar_t* graphics[] = {L"自动", L"GFX", L"RemoteFX", L"兼容"};
    const int choice = static_cast<int>(std::find(std::begin(kGraphicsOrder), std::end(kGraphicsOrder),
                                                   g_graphicsMode) - std::begin(kGraphicsOrder));
    choices(display, 68, graphics, 4, choice, HotAction::SetGraphics);
    const wchar_t* policy[] = {L"请求 GFX 和 RemoteFX，由服务器选择。",
        L"请求 GFX 图形管道，关闭经典 RemoteFX。", L"关闭 GFX，允许经典 RemoteFX 和快速路径。",
        L"关闭 GFX、RemoteFX 和快速路径输出。"};
    note(display, 104, policy[choice]);
    toggle(display, 146, L"帧处理耗时反馈 (QoE)", g_qoeFeedback, HotAction::ToggleQoe, gfx);
    note(display, 182, L"向服务器反馈帧处理耗时，仅 32 位色深的自动 / GFX 会话生效。");

    const auto input = card(false, 238, 176, L"鼠标指针");
    caption(input, 40, L"指针样式");
    const wchar_t* pointers[] = {L"跟随远端", L"本地箭头", L"圆环"};
    choices(input, 66, pointers, 3, g_pointerStyle, HotAction::SetPointerStyle);
    note(input, 104, g_pointerStyle == 0 ?
          L"显示远端发送的文本、拖动、缩放等指针形状。不可用时显示箭头。" :
          L"在远程画面内使用固定指针。抓手模式仍使用移动指针。");

    const auto decode = card(true, 0, 224, L"视频解码");
    const auto encode = card(true, 238, 176, L"视频编码");
    const bool videoCodecEnabled = gfx && g_videoCodecMode != 0;
#ifdef MYRDP_VIDEO
    caption(decode, 42, L"解码方式", videoCodecEnabled);
    const wchar_t* decoder[] = {L"软件解码", L"优先硬解"};
    choices(decode, 68, decoder, 2, g_hardwareDecode, HotAction::SetDecoder, videoCodecEnabled);
    note(decode, 104, !gfx ? L"当前图形管道不使用 H.264 视频解码。" :
         (g_videoCodecMode == 0 ? L"无损 RGB 模式不使用视频解码。" :
          (g_hardwareDecode ? L"优先硬件加速解码，初始化失败时自动回退软件解码。"
                            : L"使用 Windows Media Foundation 软件解码。")));
#else
    caption(decode, 42, L"解码方式", false);
    const wchar_t* decoder[] = {L"软件解码", L"优先硬解"};
    choices(decode, 68, decoder, 2, 0, HotAction::SetDecoder, false);
    note(decode, 104, L"当前运行库未包含视频解码扩展。");
#endif
    caption(decode, 146, L"生效条件");
    note(decode, 178, L"仅 32 位色深的自动 / GFX 会话选择 H.264 / H.265 时使用视频解码。");

#ifdef MYRDP_VIDEO
    caption(encode, 40, L"编码偏好", gfx);
    const wchar_t* codecs[] = {L"无损 RGB", L"H.264", L"优先 H.265"};
    choices(encode, 66, codecs, 3, g_videoCodecMode, HotAction::SetVideoCodec, gfx);
    note(encode, 104, !gfx ? L"设为自动或 GFX 后可选；仅 32 位色深会话生效。" :
         (g_videoCodecMode == 0 ? L"像素级无损 RGB（推荐），避免浅色边缘出现块状粉色色偏。"
          : g_videoCodecMode == 2 ? L"请求 HEVC 4:4:4，带宽更低但属有损编码，浅色区域可能出现色块。"
                                  : L"请求 H.264 AVC444，带宽更低但属有损编码，浅色区域可能出现色块。"));
#else
    caption(encode, 40, L"编码偏好", false);
    const wchar_t* codecs[] = {L"无损 RGB", L"H.264", L"优先 H.265"};
    choices(encode, 66, codecs, 3, 0, HotAction::SetVideoCodec, false);
    note(encode, 104, L"当前运行库未包含视频编码协商扩展。");
#endif
    Label(canvas, g_fontCaption, kTextFaint,
          L"提示：悬停远程画面顶部的延迟、网速或帧率标签，可查看实时网络与解码指标。",
          RECT{left+2, top+434, right, top+460});
}

// ---------------------------------------------------------------------------
// 页面：关于
// ---------------------------------------------------------------------------
void DrawAboutPage(HEXCANVAS canvas, const RECT& client) {
    const int left = ContentLeft();
    const int right = client.right - kContentRight;
    RECT title{left, kTitleTop, right - 240, kTitleTop + 42};
    Label(canvas, g_fontTitle, kTextTitle, L"关于 MyRDP", title);

    RECT card{left, kCardTop, right, kCardTop + 568};
    DrawCard(canvas, card);

    RECT tile{card.left + 32, card.top + 32, card.left + 96, card.top + 96};
    FillRounded(canvas, kPrimarySoft, tile, 16);
    Icon(canvas, L"logo", tile.left + 14, tile.top + 14, 36, kPrimary);

    RECT nameRc{tile.right + 20, card.top + 34, card.right - 32, card.top + 68};
    Label(canvas, g_fontLogo, kTextTitle, L"MyRDP", nameRc);
    RECT versionRc{tile.right + 20, card.top + 70, card.right - 32, card.top + 94};
    const std::wstring versionText = std::wstring(L"版本 ") + kAppVersion;
    Label(canvas, g_fontCaption, kTextMuted, versionText.c_str(), versionRc);

    const int x = card.left + 32, end = card.right - 32;
    int y = card.top + 112;
    auto section = [&](const wchar_t* name) {
        LineH(canvas, kDivider, x, end, y);
        Label(canvas, g_fontSection, kTextTitle, name, RECT{x,y+6,end,y+40});
        y += 44;
    };
    auto row = [&](const wchar_t* name, const wchar_t* description) {
        Label(canvas, g_fontCaptionBold, kTextBody, name, RECT{x,y,x+112,y+20});
        Label(canvas, g_fontCaption, kTextMuted, description, RECT{x+116,y+2,end,y+42},
              DT_LEFT | DT_WORDBREAK);
        y += 44;
    };
    section(L"远程桌面与安全");
    row(L"远程桌面", L"使用 RDP 协议连接远程桌面。主连接通过 TCP 建立，可协商 UDP 辅助通道。");
    row(L"传输加密", L"TLS 加密传输。自动接受不受信任或已变更的证书，请仅连接可信设备。");
    row(L"网络级别身份验证", L"启用 NLA 时，CredSSP 在建立桌面会话前验证身份。仅 TLS 模式不使用 NLA。");
    row(L"文件共享", L"通过 RDPDR 和 MS-RDPEFS 将选定目录映射到远端。剪贴板通过 CLIPRDR 同步文本和文件。");
#ifdef MYRDP_VIDEO
    row(L"图像与视频", L"支持 GFX 和 RemoteFX。H.264 和 H.265 由 Windows Media Foundation 解码。");
#else
    row(L"图像", L"支持 GFX 图形管道和 RemoteFX，实际编码由客户端与服务器协商。");
#endif
    section(L"开源组件与许可");
    row(L"协议与加密", L"FreeRDP 3.35.0、WinPR 和 OpenSSL 3 均采用 Apache License 2.0。");
    row(L"数据处理", L"cJSON 用于处理 JSON 数据（MIT 许可），zlib 用于压缩和解压（zlib 许可）。");
    row(L"用户界面", L"ExDUIR 负责界面绘制，使用 Windows Direct2D 和 DirectWrite。");
}

// ---------------------------------------------------------------------------
// 重绘与视图同步
// ---------------------------------------------------------------------------
void RefreshWindow(HWND hWnd) {
    if (!hWnd || !g_exDui) return;
    // ExDUIR 只有在“重绘背景”标志置位时才会回调 WM_ERASEBKGND；
    // Ex_DUISetLong(ENGINE_LONG_CRBKG) 会置位该标志并触发整窗背景重绘。
    Ex_DUISetLong(g_exDui, ENGINE_LONG_CRBKG, static_cast<size_t>(kPageBg));
    InvalidateRect(hWnd, nullptr, FALSE);
    UpdateWindow(hWnd);
}

void LayoutSessionWindow() {
    const bool rounded = !g_sessionFullscreen && !IsZoomed(g_mainWindow);
    const float scale = static_cast<float>(GetDpiForWindow(g_mainWindow)) / 96.0f;
    Current().window.SetBounds(SessionBodyRect(), rounded ? 13.0f * scale : 0.0f);
}

void SyncSessionView() {
    if (!Current().window.IsOpen()) { SyncOverlayWindow(); return; }
    const RdpWindowState st = Current().window.State();
    const bool active = (st == RdpWindowState::Connecting || st == RdpWindowState::Connected);
    const bool minimized = g_mainWindow && IsIconic(g_mainWindow);
    const bool show = (g_page == Page::Session) && active && !minimized && !g_confirmDisconnect;
    if (active && !minimized) LayoutSessionWindow();
    const bool entering = show && !IsWindowVisible(Current().window.Window());
    if (entering) {
        SetWindowPos(Current().window.Window(), g_sessionFullscreen ? HWND_TOPMOST : HWND_NOTOPMOST,
                     0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }
    Current().window.SetVisible(show, minimized && g_page == Page::Session && active, g_sessionFullscreen);
    if (entering) {
        if (HWND child = GetWindow(Current().window.Window(), GW_CHILD)) SetFocus(child);
    }
    // 界面尺寸/侧栏/全屏变化都不再请求改变远程分辨率，也不对远程画面做缩放。
    SyncOverlayWindow();
}

void ApplyUiChange() {
    SyncSessionView();
    if (g_mainWindow) RefreshWindow(g_mainWindow);
}

void RestoreWindowFromFullscreen() {
    if (!g_mainWindow) return;
    if (HWND popup = Current().window.Window()) {
        SetWindowPos(popup, HWND_NOTOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    if (g_restoreWasZoomed) {
        ShowWindow(g_mainWindow, SW_MAXIMIZE);
        SetWindowPos(g_mainWindow, HWND_NOTOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
        return;
    }
    const int width = std::max<int>(kMinWindowWidth, g_restoreWindowRect.right - g_restoreWindowRect.left);
    const int height = std::max<int>(kMinWindowHeight, g_restoreWindowRect.bottom - g_restoreWindowRect.top);
    SetWindowPos(g_mainWindow, HWND_NOTOPMOST, g_restoreWindowRect.left, g_restoreWindowRect.top, width, height,
                 SWP_NOOWNERZORDER | SWP_NOACTIVATE);
}

void SetSessionFullscreen(bool enable) {
    if (!g_mainWindow || g_sessionFullscreen == enable) return;
    CancelSidebarFade();
    g_fullscreenSidebarExpanded = false;
    if (enable) {
        // 全屏切换期间取消待处理的尺寸更新。
        KillTimer(g_mainWindow, kResizeTimerId);
        g_resizePending = false;
        WINDOWPLACEMENT placement{};
        placement.length = sizeof(placement);
        g_restoreWasZoomed = IsZoomed(g_mainWindow) != 0;
        if (GetWindowPlacement(g_mainWindow, &placement)) {
            g_restoreWindowRect = placement.rcNormalPosition;
        } else {
            GetWindowRect(g_mainWindow, &g_restoreWindowRect);
        }
        g_sessionFullscreen = true;
        Current().window.SetPanMode(false);
        Current().window.ResetPan();
        g_fullscreenSidebarVisible = false;
        g_fullscreenSidebarExpanded = false;
        g_fullscreenSidebarArmed = false;
        g_fullscreenEdgeDwellSince = 0;
        if (g_restoreWasZoomed) ShowWindow(g_mainWindow, SW_RESTORE);
        MONITORINFO mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(MonitorFromWindow(g_mainWindow, MONITOR_DEFAULTTONEAREST), &mi)) {
            SetWindowPos(g_mainWindow, HWND_TOPMOST, mi.rcMonitor.left, mi.rcMonitor.top,
                         mi.rcMonitor.right - mi.rcMonitor.left, mi.rcMonitor.bottom - mi.rcMonitor.top,
                         SWP_NOOWNERZORDER | SWP_NOACTIVATE);
        }
        // 主窗口置顶后，承载 RDP 画面的拥有者弹出窗口也必须置顶并位于其上方，否则会被主窗口遮挡。
        if (HWND popup = Current().window.Window()) {
            SetWindowPos(popup, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        }
    } else {
        g_sessionFullscreen = false;
        g_fullscreenSidebarVisible = false;
        g_fullscreenSidebarExpanded = false;
        g_fullscreenSidebarArmed = false;
        g_fullscreenEdgeDwellSince = 0;
        RestoreWindowFromFullscreen();
    }
    SyncSessionView();
    RefreshWindow(g_mainWindow);
}

// ---------------------------------------------------------------------------
// 业务动作
// ---------------------------------------------------------------------------
void KillFormFocus() {
    if (g_page != Page::Form || !g_exDui) return;
    HEXOBJ focused = Ex_ObjGetFocus(g_exDui);
    if (focused) Ex_ObjKillFocus(focused);
}

void StartConnect(int index);
void CloseActiveSession();

void SetSidebarCollapsed(bool collapsed, bool animate) {
    if (g_sidebarCollapsed == collapsed && (animate || !g_sidebarAnimating)) return;
    if (!animate) {
        if (g_mainWindow) KillTimer(g_mainWindow, kSidebarAnimTimerId);
        g_sidebarAnimating = false;
        g_sidebarCollapsed = collapsed;
        g_sidebarAnimWidth = collapsed ? kSidebarCollapsedWidth : kSidebarWidth;
        if (g_page == Page::Form) LayoutFormEditors();
        return;
    }
    const int from = SidebarWidth();
    g_sidebarCollapsed = collapsed;
    g_sidebarAnimFrom = from;
    g_sidebarAnimTo = collapsed ? kSidebarCollapsedWidth : kSidebarWidth;
    g_sidebarAnimWidth = from;
    g_sidebarDurationMs = std::max(64.0, kSidebarAnimDuration * std::abs(g_sidebarAnimTo - from) /
                                           double(kSidebarWidth - kSidebarCollapsedWidth));
    g_sidebarAnimStartTick = GetTickCount64();
    g_sidebarAnimating = true;
    if (!g_mainWindow || !SetTimer(g_mainWindow, kSidebarAnimTimerId, kSidebarAnimIntervalMs, nullptr)) {
        g_sidebarAnimating = false;
        g_sidebarAnimWidth = g_sidebarAnimTo;
    }
    if (g_page == Page::Form) LayoutFormEditors();
}

void OpenForm(int index) {
    if (index < 0 || index >= static_cast<int>(g_devices.size())) return;
    FlushFormEdits();
    DestroyFormEditors();
    g_editIndex = index;
    g_formError.clear();
    g_formDirty = false;
    g_formPasswordVisible = false;
    ResetFormPicker();
    g_form.Load(g_devices[index]);
    g_page = Page::Form;
    CreateFormEditors();
    ApplyUiChange();
}

void DeleteDevice(int index) {
    if (index < 0 || index >= static_cast<int>(g_devices.size())) return;
    if (DeviceIsActive(index)) return;
    g_sessions.DeviceDeleted(index);
    if (g_confirmDevice > index) --g_confirmDevice;
    g_devices.erase(g_devices.begin() + index);
    SaveDevices();
}

void ShowNotice(const std::wstring& text);

void LaunchConnectionNow(int index, const std::wstring& user, const std::wstring& password,
                         const std::wstring& domain) {
    if (index < 0 || index >= static_cast<int>(g_devices.size())) return;
    const ConnectionRecord device = g_devices[index];

    const RECT body = SessionBodyRect();
    const auto id = Current().id;
    const bool opened = Current().window.Open(g_mainWindow, body, [id](RdpWindowState, const std::wstring&) {
        if (g_mainWindow) PostMessageW(g_mainWindow, kMsgSession, id, 0);
    });
    if (!opened) {
        Current().status = Current().window.Status().empty() ? L"无法启动远程桌面组件" : Current().window.Status();
    } else {
        // 由 SyncSessionView 统一决定哪个会话接收输入并显示。
        Current().window.SetVisible(false);

        RdpTarget target;
        std::wstring inlinePort;
        target.host = device.host;
        const bool endpointValid = SplitEndpoint(target.host, inlinePort);
        const std::wstring portText = inlinePort.empty() ? device.port : inlinePort;
        if (!endpointValid || target.host.empty() || !ParsePortText(portText, target.port)) {
            Current().status = L"目标地址或端口无效，请编辑连接配置";
            Current().window.Close();
            ApplyUiChange();
            return;
        }
        target.username = user;
        target.domain = domain;
        target.password = password;
        NormalizeRdpIdentity(target.username, target.domain);

        RECT client{};
        GetClientRect(g_mainWindow, &client);
        const auto [desktopW, desktopH] = RequestedDesktop(device.adaptiveResolution, device.fixedResolution, client);
        g_lastSentWidth = desktopW;
        g_lastSentHeight = desktopH;
        RdpCustomQuality custom;
        custom.colorDepth = static_cast<std::uint32_t>(ClampDepth(device.customColorDepth));
        custom.wallpaper = device.customWallpaper;
        custom.desktopComposition = true;
        custom.fontSmoothing = device.customFontSmoothing;
        custom.animations = device.customAnimations;
        custom.maxFps = device.customFps;
        RdpDisplayOptions display = MakeDisplayOptions(static_cast<QualityPreset>(ClampQuality(device.quality)),
                                                       static_cast<std::uint32_t>(desktopW),
                                                       static_cast<std::uint32_t>(desktopH),
                                                       custom);
        RdpFeatureOptions features;
        features.enableNla = g_security != 2 || g_authMode != 0;
        features.preferences.requireNla = g_security == 1 || g_authMode != 0;
        // 按需求自动放行不受信任或已变更的服务器证书，不弹确认。
        features.preferences.certificate = CertificatePolicy::Caller;
        features.preferences.keepAliveSeconds = kKeepAliveIdle[g_keepAlive];
        features.preferences.pointer = static_cast<PointerStyle>(g_pointerStyle);
        features.authMode = static_cast<RdpAuthMode>(ClampAuthMode(g_authMode));
        features.transportMode = ClampTransport(g_transportMode);
        features.qoeFeedback = g_qoeFeedback;
        features.pauseBackground = g_pauseBackground;
        display.enableHardwareDecode = g_hardwareDecode;
        display.preferHevc = g_preferHevc;
        display.losslessRgb = g_videoCodecMode == 0;
        features.graphicsMode = ClampGraphicsMode(g_graphicsMode);
        features.restrictedAdminHash = NormalizeNtlmHash(device.restrictedAdminHash);
        if (features.authMode == RdpAuthMode::RestrictedAdmin) {
            target.password = features.restrictedAdminHash;
            target.username = user.empty() ? device.username : user;
            target.domain = domain.empty() ? device.domain : domain;
            NormalizeRdpIdentity(target.username, target.domain);
        } else if (features.authMode == RdpAuthMode::BlankPassword) {
            target.password.clear();
        }
        features.enableAudio = ResolveFeatureOverride(device.audioOverride, g_enableAudio);
#ifdef MYRDP_USB
        if (device.usb.enabled) {
            features.usbIds = device.usb.ids;
            features.serialPorts = device.usb.ports;
        }
#endif
        features.enableMicrophone = ResolveFeatureOverride(device.micOverride, g_enableMic);
        features.enableClipboard = ResolveFeatureOverride(device.clipboardOverride, g_enableClipboard);
        display.dynamicResolution = false;
        // 远程桌面与视图始终 1:1 对应，不启用画面缩放
        const bool started = Current().window.Connect(target, display, device.redirectDrives, features,
                                               device.redirectDrives ? g_sharedFolder : L"");
        if (!started) {
            Current().status = Current().window.Status().empty() ? L"无法发起远程连接" : Current().window.Status();
        }
    }
    ApplyUiChange();
}

void SwitchSession(int index) {
    if (!DeviceIsActive(index)) return;
    FlushFormEdits();
    DestroyFormEditors();
    g_editIndex = -1;
    g_collapseOnFirstFrame = false;
    g_sessions.Select(index);
    if (index < g_sidebarFirst || index >= g_sidebarFirst + g_sidebarCapacity)
        g_sidebarFirst = std::max(0, index - g_sidebarCapacity + 1);
    g_page = Page::Session;
    if (g_sessionFullscreen) {
        Current().window.SetPanMode(false);
        Current().window.ResetPan();
    }
    ApplyUiChange();
    if (g_fullscreenSidebarVisible) RefreshOverlay();
}

void LaunchConnection(int index, const std::wstring& user, const std::wstring& password,
                      const std::wstring& domain, bool preservePage = false) {
    if (index < 0 || index >= static_cast<int>(g_devices.size()) || !g_mainWindow) return;

    if (DeviceIsActive(index)) { SwitchSession(index); return; }
    if (g_sessions.Find(index)) g_sessions.Remove(index);
    const ConnectionRecord& device = g_devices[index];
    g_sessions.Select(index);
    Current().starting = true;
    Current().title = device.name;
    Current().endpoint = device.host + L":" + device.port;
    Current().status = L"正在连接";
    g_dotsPhase = 0;
    g_resizePending = false;
    if (preservePage) {
        // 全屏下切换设备直接连接：不打开配置页，保持全屏会话页等待新画面。
        FlushFormEdits();
        DestroyFormEditors();
        g_editIndex = -1;
        g_page = Page::Session;
    } else if (g_page != Page::Form || g_editIndex != index) {
        OpenForm(index);
    }
    g_collapseOnFirstFrame = !preservePage;
    ApplyUiChange();

    // FreeRDP performs the handshake on its own worker. No shared pending slot
    // can be overwritten by a second device's request.
    LaunchConnectionNow(index, user, password, domain);
    Current().starting = false;
    if (!SessionIsActive()) PostMessageW(g_mainWindow, kMsgSession, Current().id, 0);
}

// 拆分「地址[:端口]」：未写端口时返回空串；端口非法返回 false。
bool SplitEndpoint(std::wstring& host, std::wstring& port) {
    host = Trim(host);
    port.clear();
    const size_t pos = host.find(L':');
    if (pos == std::wstring::npos) return true;
    if (host.find(L':', pos + 1) != std::wstring::npos) return true;  // IPv6 字面量不做拆分
    const std::wstring suffix = Trim(host.substr(pos + 1));
    host = Trim(host.substr(0, pos));
    if (suffix.empty()) return true;
    std::uint16_t parsedPort = 0;
    if (!ParsePortText(suffix, parsedPort)) return false;
    port = suffix;
    return true;
}

bool ValidateRecordForConnect(int index, std::wstring& message, int& field) {
    const ConnectionRecord& record = g_devices[index];
    field = kFieldHost;
    std::wstring host = record.host;
    std::wstring inlinePort;
    if (Trim(host).empty()) {
        message = L"请输入目标主机的地址";
        return false;
    }
    if (!SplitEndpoint(host, inlinePort)) {
        message = L"端口必须是 1–65535 之间的数字，格式：地址:端口";
        return false;
    }
    if (host.empty()) {
        message = L"请输入目标主机的地址";
        return false;
    }
    const std::wstring port = inlinePort.empty() ? record.port : inlinePort;
    std::uint16_t parsedPort = 0;
    if (!ParsePortText(port, parsedPort)) {
        field = kFieldHost;
        message = L"端口必须是 1–65535 之间的数字";
        return false;
    }
    const int authMode = ClampAuthMode(g_authMode);
    if (authMode == static_cast<int>(RdpAuthMode::RestrictedAdmin)) {
    }
    if (authMode == 0) {
        if (record.username.empty()) {
            field = kFieldUser;
            message = L"请输入账号";
            return false;
        }
        if (record.password.empty()) {
            field = kFieldPassword;
            message = L"请输入密码";
            return false;
        }
    } else if (authMode == 1) {
        if (record.username.empty()) {
            field = kFieldUser;
            message = L"请输入本地账户用户名";
            return false;
        }
    } else {
        if (record.username.empty()) {
            field = kFieldUser;
            message = L"请输入 Restricted Admin 用户名";
            return false;
        }
        if (NormalizeNtlmHash(record.restrictedAdminHash).empty()) {
            field = kFieldHash;
            message = L"NTLM Hash 必须是 32 位十六进制字符";
            return false;
        }
    }
#ifdef MYRDP_USB
    if (record.usb.enabled && !UsbSelectionPresent(record.usb)) {
        field = -1;
        message = L"请插入所选 USB 设备或取消透传";
        return false;
    }
#endif
    if (record.redirectDrives && g_sharedFolder.empty()) {
        field = -1;
        message = L"请先在设置中选择共享文件夹";
        return false;
    }
    return true;
}

// 异步检查期间设备列表可能增删，回调里按内容重新定位，避免下标漂移把 A 的凭据发往 B。
int FindDeviceIndex(const ConnectionRecord& device) {
    for (size_t i = 0; i < g_devices.size(); ++i) {
        const ConnectionRecord& candidate = g_devices[i];
        if (candidate.host == device.host && candidate.port == device.port &&
            candidate.name == device.name && candidate.username == device.username)
            return static_cast<int>(i);
    }
    return -1;
}

// 共享文件夹可能指向网络盘或已拔走的映射盘，存在性检查放到工作线程，界面线程不参与等待。
void ConnectAfterFolderCheck(int index, const ConnectionRecord& device, bool preservePage) {
    if (!device.redirectDrives || g_sharedFolder.empty()) {
        LaunchConnection(index, device.username, device.password, L"", preservePage);
        return;
    }
    const std::wstring folder = g_sharedFolder;
    auto available = std::make_shared<bool>(false);
    RunOffThread([folder, available] {
        const DWORD attrs = GetFileAttributesW(folder.c_str());
        *available = attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }, [device, preservePage, available] {
        const int current = FindDeviceIndex(device);
        if (current < 0) return;
        if (*available) {
            const ConnectionRecord& target = g_devices[current];
            LaunchConnection(current, target.username, target.password, L"", preservePage);
            return;
        }
        if (preservePage && g_sessionFullscreen) SetSessionFullscreen(false);
        if (g_page != Page::Form || g_editIndex != current) OpenForm(current);
        g_formError = L"共享文件夹不存在，请在设置中重新选择";
        if (g_mainWindow) PostMessageW(g_mainWindow, kMsgRefresh, 0, 0);
    });
}

void StartConnect(int index) {
    if (DeviceIsActive(index)) { SwitchSession(index); return; }
    if (index < 0 || index >= static_cast<int>(g_devices.size())) return;
    FlushFormEdits();
    std::wstring error;
    int field = -1;
    if (!ValidateRecordForConnect(index, error, field)) {
        if (g_page != Page::Form || g_editIndex != index) OpenForm(index);
        g_formError = error;
        if (field >= 0 && g_edits[field] && FormFieldVisible(field)) Ex_ObjSetFocus(g_edits[field]);
        if (g_mainWindow) PostMessageW(g_mainWindow, kMsgRefresh, 0, 0);
        return;
    }
    const ConnectionRecord device = g_devices[index];
    ConnectAfterFolderCheck(index, device, false);
}

void CloseActiveSession() {
    g_collapseOnFirstFrame = false;
    if (g_page == Page::Form) {
        // 连接过程中取消/断开时仍停留在配置页，离开前必须移除悬浮在页面上的输入框控件。
        FlushFormEdits();
        DestroyFormEditors();
        g_editIndex = -1;
    }
    g_sessions.Remove(Current().device);
    for (const auto& entry : g_sessions.Entries()) {
        if (IsLive(entry)) {
            SwitchSession(entry.device);
            return;
        }
    }
    g_page = Page::Remote;
    g_fullscreenSidebarExpanded = false;
    g_fullscreenSidebarArmed = false;
    g_fullscreenEdgeDwellSince = 0;
    if (g_sessionFullscreen) SetSessionFullscreen(false);
    g_fullscreenSidebarVisible = false;
    if (g_overlayWindow && IsWindowVisible(g_overlayWindow)) ShowWindow(g_overlayWindow, SW_HIDE);
    if (g_sidebarAutoCollapsed) {
        g_sidebarAutoCollapsed = false;
        SetSidebarCollapsed(false, false);
    }

}

void CancelPendingSidebarOpen() {
    if (g_pendingSidebarOpenIndex >= 0) {
        if (g_mainWindow) KillTimer(g_mainWindow, kSidebarOpenTimerId);
        g_pendingSidebarOpenIndex = -1;
    }
}

// 全屏下双击未连接设备：直接切换到该设备并保持全屏；配置不完整时才退出全屏回到配置页报错。
void StartFullscreenConnect(int index) {
    if (index < 0 || index >= static_cast<int>(g_devices.size())) return;
    std::wstring error;
    int field = -1;
    if (!ValidateRecordForConnect(index, error, field)) {
        if (g_sessionFullscreen) SetSessionFullscreen(false);
        StartConnect(index);
        return;
    }
    const ConnectionRecord device = g_devices[index];
    ConnectAfterFolderCheck(index, device, true);
}

bool ConsumeSidebarDoubleClick(int index) {
    const ULONGLONG now = GetTickCount64();
    if (g_lastSidebarClickIndex != index || now - g_lastSidebarClickTick > kSidebarOpenDelayMs) return false;
    CancelPendingSidebarOpen();
    g_lastSidebarClickIndex = -1;
    g_lastSidebarClickTick = 0;
    return true;
}

void HandleSidebarDoubleClick(int index, bool fullscreen) {
    if (DeviceIsActive(index)) {
        g_confirmDisconnect = true;
        g_confirmDevice = index;
        ApplyUiChange();
    } else if (fullscreen) StartFullscreenConnect(index);
    else StartConnect(index);
}

void HandleSidebarClick(int index) {
    if (index < 0 || index >= static_cast<int>(g_devices.size())) return;
    if (ConsumeSidebarDoubleClick(index)) {
        HandleSidebarDoubleClick(index, false);
        return;
    }
    g_lastSidebarClickIndex = index;
    g_lastSidebarClickTick = GetTickCount64();
    if (DeviceIsActive(index)) {
        CancelPendingSidebarOpen();
        SwitchSession(index);
    } else if (g_page == Page::Form && g_editIndex == index) {
        CancelPendingSidebarOpen();
    } else {
        // 延迟打开配置页，避免双击连接时配置页和输入框先闪现一帧。
        CancelPendingSidebarOpen();
        g_pendingSidebarOpenIndex = index;
        if (g_mainWindow) SetTimer(g_mainWindow, kSidebarOpenTimerId, kSidebarOpenDelayMs, nullptr);
    }
}

// 全屏侧栏点击规则：单击只切换到已连接设备（未连接设备单击无效、不退出全屏、不开配置页）；
// 双击则直接连接该设备，或对当前已连接设备弹出断开确认。
void HandleFullscreenSidebarClick(int index) {
    if (index < 0 || index >= static_cast<int>(g_devices.size())) return;
    if (ConsumeSidebarDoubleClick(index)) {
        HandleSidebarDoubleClick(index, true);
        return;
    }
    CancelPendingSidebarOpen();
    g_lastSidebarClickIndex = index;
    g_lastSidebarClickTick = GetTickCount64();
    if (DeviceIsActive(index)) SwitchSession(index);
}

void OpenSelectionPanel(bool usb) {
    ResetFormPicker();
    KillFormFocus();
    g_picker = {};
    g_picker.open = true;
    g_picker.usb = usb;
    g_picker.draft = g_form.usb;
    g_picker.folder = g_sharedFolder;
    g_picker.Refresh();
    if (g_page == Page::Form) LayoutFormEditors();
    ApplyUiChange();
}

void CloseSelectionPanel() {
    g_picker = {};
    if (g_page == Page::Form) LayoutFormEditors();
    g_hoverAction = g_pressedAction = HotAction::None;
}

void PerformAction(HotAction action, int index) {
    if (action != HotAction::VideoDetails) CloseTip();
    if (action != HotAction::DeviceSidebar) {
        CancelPendingSidebarOpen();
        g_lastSidebarClickIndex = -1;
        g_lastSidebarClickTick = 0;
    }
    switch (action) {
    case HotAction::NavRemote:
        FlushFormEdits();
        DestroyFormEditors();
        g_editIndex = -1;
        g_page = Page::Remote;
        if (g_sessionFullscreen) SetSessionFullscreen(false);
        break;
    case HotAction::NavSettings:
        FlushFormEdits();
        DestroyFormEditors();
        g_editIndex = -1;
        g_page = Page::Settings;
        if (g_sessionFullscreen) SetSessionFullscreen(false);
        break;
    case HotAction::NavAbout:
        FlushFormEdits();
        DestroyFormEditors();
        g_editIndex = -1;
        g_page = Page::About;
        if (g_sessionFullscreen) SetSessionFullscreen(false);
        break;
    case HotAction::AddDevice: {
        if (g_sessionFullscreen) SetSessionFullscreen(false);
        FlushFormEdits();
        ConnectionRecord record;
        record.name = L"新设备";
        g_devices.push_back(record);
        const int newIndex = static_cast<int>(g_devices.size()) - 1;
        SaveDevices();
        OpenForm(newIndex);
        return;
    }
    case HotAction::CloseWindow:
        PostMessageW(g_mainWindow, WM_CLOSE, 0, 0);
        return;
    case HotAction::MinimizeWindow:
        if (g_mainWindow) ShowWindow(g_mainWindow, SW_MINIMIZE);
        return;
    case HotAction::MaximizeWindow:
        if (g_mainWindow) ShowWindow(g_mainWindow, IsZoomed(g_mainWindow) ? SW_RESTORE : SW_MAXIMIZE);
        return;
    case HotAction::SidebarToggle: {
        if (g_sessionFullscreen) {
            g_fullscreenSidebarExpanded = !g_fullscreenSidebarExpanded;
            CancelSidebarFade();
            SyncOverlayWindow();
            return;
        }
        g_sidebarAutoCollapsed = false;
        SetSidebarCollapsed(!g_sidebarCollapsed, true);
        break;
    }
    case HotAction::DeviceSidebar:
        if (g_sessionFullscreen) {
            HandleFullscreenSidebarClick(index);
            return;
        }
        HandleSidebarClick(index);
        return;
    case HotAction::DeviceSidebarDelete: {
        if (DeviceIsActive(index)) return;
        if (g_sessionFullscreen) SetSessionFullscreen(false);
        if (index < 0 || index >= static_cast<int>(g_devices.size())) return;
        if (g_page == Page::Form && g_editIndex == index) {
            if (g_mainWindow) KillTimer(g_mainWindow, kFormSaveTimerId);
            g_formDirty = false;
            DestroyFormEditors();
            g_editIndex = -1;
            ResetFormPicker();
            DeleteDevice(index);
            g_page = Page::Remote;
        } else {
            FlushFormEdits();
            DeleteDevice(index);
            if (g_editIndex > index) --g_editIndex;
        }
        break;
    }
    case HotAction::FormQuality:
        g_form.quality = ClampQuality(index);
        break;
    case HotAction::FormToggleAdaptive:
        g_form.adaptive = !g_form.adaptive;
        break;
    case HotAction::FormFixedResolution:
        if (!g_form.adaptive && index >= 0 && index < kResolutionCount) {
            g_form.fixedResolution = index;
        }
        break;
    case HotAction::FormCustomDepth:
        g_form.customDepth = index == 0 ? 16 : (index == 1 ? 24 : 32);
        break;
    case HotAction::FormCustomWallpaper:
        g_form.customWallpaper = !g_form.customWallpaper;
        break;
    case HotAction::FormCustomFontSmoothing:
        g_form.customFontSmoothing = !g_form.customFontSmoothing;
        break;
    case HotAction::FormCustomAnimations:
        g_form.customAnimations = !g_form.customAnimations;
        break;
    case HotAction::FormPasswordToggle: {
        if (!g_edits[kFieldPassword]) break;
        g_formPasswordVisible = !g_formPasswordVisible;
        // kEditSetPasswordMode 的 wParam 为 TRUE 时开启掩码，因此可见时应传 FALSE。
        Ex_ObjSendMessage(g_edits[kFieldPassword], kEditSetPasswordMode,
                          g_formPasswordVisible ? FALSE : TRUE, 0);
        Ex_ObjSetFocus(g_edits[kFieldPassword]);
        break;
    }
    case HotAction::FormToggleFeature: {
        if (index == 0)
            g_form.audioOverride = ResolveFeatureOverride(g_form.audioOverride, g_enableAudio) ? 0 : 1;
        else if (index == 1)
            g_form.micOverride = ResolveFeatureOverride(g_form.micOverride, g_enableMic) ? 0 : 1;
        else if (index == 2)
            g_form.clipboardOverride = ResolveFeatureOverride(g_form.clipboardOverride, g_enableClipboard) ? 0 : 1;
#ifdef MYRDP_USB
        else if (index == 3) {
            if (g_form.usb.ids.empty() && g_form.usb.ports.empty()) return OpenSelectionPanel(true);
            g_form.usb.enabled = !g_form.usb.enabled;
            g_formError.clear();
        }
#endif
        break;
    }
    case HotAction::FormIconToggle:
        ToggleFormPicker(FormPicker::Icon);
        g_hoverAction = HotAction::None;
        g_hoverIndex = 0;
        break;
    case HotAction::FormColorToggle:
        ToggleFormPicker(FormPicker::Color);
        g_hoverAction = HotAction::None;
        g_hoverIndex = 0;
        break;
    case HotAction::FormIcon:
        if (index >= 0 && index < kDeviceIconCount) g_form.icon = kDeviceIcons[index].key;
        CloseFormPicker();
        break;
    case HotAction::FormColor:
        g_form.iconColor = ClampDeviceColor(index);
        CloseFormPicker();
        break;
#ifdef MYRDP_USB
    case HotAction::FormPickUsb:
        return OpenSelectionPanel(true);
#endif
    case HotAction::PickerItem:
        if (!g_picker.open || index < 0 || index >= static_cast<int>(g_picker.rows.size())) return;
        if (g_picker.usb) {
            const auto& row = g_picker.rows[index];
            if (row.kind == UsbDriverKind::Serial) g_picker.draft.TogglePort(row.id);
            else g_picker.draft.Toggle(row.id);
        }
        else {
            g_picker.folder = g_picker.rows[index].id;
            g_picker.Refresh();
        }
        return ApplyUiChange();
    case HotAction::PickerUp: {
        auto& path = g_picker.folder;
        const auto pos = path.find_last_of(L"\\/");
        if (pos == std::wstring::npos || path.size() <= 3) path.clear();
        else path.resize(pos == 2 ? 3 : pos);
        g_picker.Refresh();
        return ApplyUiChange();
    }
    case HotAction::PickerPage:
        g_picker.Move(index);
        return ApplyUiChange();
    case HotAction::PickerRefresh:
        g_picker.Refresh();
        return ApplyUiChange();
    case HotAction::PickerCancel:
        CloseSelectionPanel();
        return ApplyUiChange();
    case HotAction::PickerApply:
        if (!g_picker.open) return;
        if (g_picker.usb) {
            g_form.usb = g_picker.draft;
            g_form.usb.UpdateEnabled();
        } else {
            if (g_picker.scanning) return;
            const std::wstring folder = g_picker.folder;
            const unsigned seq = g_picker.token;
            auto exists = std::make_shared<bool>(false);
            RunOffThread([folder, exists] {
                const auto attr = GetFileAttributesW(folder.c_str());
                *exists = attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
            }, [folder, seq, exists] {
                if (!g_picker.open || g_picker.usb || g_picker.token != seq) return;
                if (!*exists || !g_picker.error.empty()) {
                    g_picker.Refresh();
                    ApplyUiChange();
                    return;
                }
                g_sharedFolder = folder;
                if (g_page == Page::Form) g_form.drives = true;
                SaveSettings();
                CloseSelectionPanel();
                g_formError.clear();
                ApplyUiChange();
            });
            return;
        }
        CloseSelectionPanel();
        g_formError.clear();
        break;
    case HotAction::FormToggleDrives:
        if (g_sharedFolder.empty() && !g_form.drives) return OpenSelectionPanel(false);
        g_form.drives = !g_form.drives;
        g_formError.clear();
        break;
    case HotAction::DeviceConnect:
        StartConnect(index);
        return;
    case HotAction::DeviceEdit:
        OpenForm(index);
        return;
    case HotAction::DeviceDelete:
        DeleteDevice(index);
        break;
    case HotAction::SessionBanner:
        SwitchSession(Current().device);
        return;
    case HotAction::SessionDisconnect:
        CloseActiveSession();
        break;
    case HotAction::SessionFullscreen:
        if (!g_sessionFullscreen && g_page != Page::Session && SessionIsActive())
            SwitchSession(Current().device);
        SetSessionFullscreen(!g_sessionFullscreen);
        return;
    case HotAction::SessionFolder:
        if (Current().device == index && Current().window.CanOpenSharedFolder()) {
            if (g_page != Page::Session) SwitchSession(index);
            Current().window.OpenSharedFolder();
        }
        return;
    case HotAction::SessionPan: {
        Current().window.SetPanMode(!Current().window.PanMode());
        if (g_mainWindow) RefreshWindow(g_mainWindow);
        return;
    }
    case HotAction::ModalBackdrop:
        if (g_picker.open && !g_confirmDisconnect) {
            if (index == 0) CloseSelectionPanel();
            return ApplyUiChange();
        }
        g_confirmDisconnect = false;
        g_confirmDevice = -1;
        break;
    case HotAction::ConfirmCancel:
        g_confirmDisconnect = false;
        g_confirmDevice = -1;
        break;
    case HotAction::ConfirmDisconnect:
        g_confirmDisconnect = false;
        g_confirmDevice = -1;
        CloseActiveSession();
        break;
    case HotAction::SessionRetry:
        if (Current().device >= 0) {
            // Authentication failures must not be retried with the same
            // credentials. Repeated attempts can lock the remote account.
            if (Current().status.find(L"登录失败") != std::wstring::npos) {
                OpenForm(Current().device);
                return;
            }
            StartConnect(Current().device);
            return;
        }
        g_page = Page::Remote;
        break;
    case HotAction::ToggleAutoStart:
        g_autoStart = !g_autoStart;
        ApplyAutoStart(g_autoStart);
        g_autoStart = ReadAutoStart();
        break;
    case HotAction::BrowseSharedFolder:
        return OpenSelectionPanel(false);
    case HotAction::ClearSharedFolder:
        if (!g_sharedFolder.empty()) {
            g_sharedFolder.clear();
            SaveSettings();
        }
        break;
    case HotAction::SetAuthMode:
        g_authMode = ClampAuthMode(index);
        SaveSettings();
        break;
    case HotAction::SettingsTab:
        g_settingsTab = std::clamp(index, 0, 2);
        break;
    case HotAction::RecordScreenshot:
        SetFocus(g_mainWindow);
        screenshot::Record(g_mainWindow, true);
        break;
    case HotAction::ToggleSnipPicker:
        screenshot::picker = !screenshot::picker;
        SaveSettings();
        break;
    case HotAction::ToggleScreenshot:
        screenshot::Enable(g_mainWindow, !screenshot::enabled);
        SaveSettings();
        break;
    case HotAction::ToggleSnipGroup:
        if (index >= 0 && index < static_cast<int>(std::size(screenshot::groups))) {
            screenshot::ToggleGroup(screenshot::groups[index]);
            SaveSettings();
        }
        break;
    case HotAction::ToggleSnipButton:
        if (index >= 0 && index < static_cast<int>(std::size(screenshot::buttons))) {
            auto& button = screenshot::buttons[index];
            button.visible = !button.visible;
            SaveSettings();
        }
        break;
    case HotAction::SetSecurity:
        if (g_authMode != 0) break;
        g_security = std::clamp(index, 0, 2);
        SaveSettings();
        break;
    case HotAction::SetKeepAlive:
        g_keepAlive = std::clamp(index, 0, 4);
        SaveSettings();
        break;
    case HotAction::SetPointerStyle:
        g_pointerStyle = std::clamp(index, 0, 2);
        SaveSettings();
        break;
    case HotAction::SetTransport:
        g_transportMode = ClampTransport(index);
        SaveSettings();
        break;
    case HotAction::VideoDetails:
        return;
    case HotAction::ToggleQoe:
        if (!GraphicsPolicy(g_graphicsMode, true).gfx) break;
        g_qoeFeedback = !g_qoeFeedback;
        SaveSettings();
        break;
    case HotAction::ToggleBackground:
        g_pauseBackground = !g_pauseBackground;
        SaveSettings();
        break;
    case HotAction::FormCustomFps:
        g_form.customFps = index == 0 ? 15 : index == 2 ? 60 : 30;
        break;
    case HotAction::SetDecoder:
        if (!GraphicsPolicy(g_graphicsMode, true).gfx || g_videoCodecMode == 0) break;
        g_hardwareDecode = index == 1;
        SaveSettings();
        break;
    case HotAction::SetVideoCodec:
        if (!GraphicsPolicy(g_graphicsMode, true).gfx) break;
        g_videoCodecMode = std::clamp(index, 0, 2);
        g_preferHevc = g_videoCodecMode == 2;
        SaveSettings();
        break;
    case HotAction::SetGraphics:
        g_graphicsMode = kGraphicsOrder[ClampGraphicsMode(index)];
        SaveSettings();
        break;
    default:
        break;
    }
    if (g_page == Page::Form) {
        SyncFormToRecord(true);
        g_formDirty = false;
        if (g_mainWindow) KillTimer(g_mainWindow, kFormSaveTimerId);
    } else {
        ResetFormPicker();
    }
    ApplyUiChange();
}

bool InFloatingSidebar(POINT point);

bool ScrollDevices(WPARAM wParam, LPARAM lParam) {
    if (!g_mainWindow || g_confirmDisconnect) return false;
    POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    ScreenToClient(g_mainWindow, &pt);
    const bool sidebar = g_sessionFullscreen ? InFloatingSidebar(pt) : pt.x >= 0 && pt.x < SidebarWidth();
    if (!sidebar && g_page != Page::Remote) return false;
    int& first = sidebar ? g_sidebarFirst : g_remoteFirst;
    const int capacity = sidebar ? g_sidebarCapacity : g_remoteCapacity;
    const int step = GET_WHEEL_DELTA_WPARAM(wParam) > 0 ? -1 : 1;
    const int next = std::clamp(first + step, 0, std::max(0, int(g_devices.size()) - capacity));
    if (next != first) {
        CancelPendingSidebarOpen();
        g_lastSidebarClickIndex = -1;
        g_hoverAction = HotAction::None;
        first = next;
        if (g_sessionFullscreen) RefreshOverlay();
        else RefreshWindow(g_mainWindow);
    }
    return true;
}

struct HotspotUi {
    HWND window = nullptr;
    const std::vector<Hotspot>* hotspots = nullptr;
    bool overlay = false;
};

void RefreshHotspotUi(const HotspotUi& ui) {
    if (ui.overlay) RefreshOverlay();
    else RefreshWindow(ui.window);
}

void UpdateHotspotHover(const HotspotUi& ui, LPARAM lParam) {
    const int x = GET_X_LPARAM(lParam);
    const int y = GET_Y_LPARAM(lParam);
    const Hotspot* hit = FindHotspotIn(*ui.hotspots, x, y);
    HoverTip(ui.window, hit);
    const HotAction action = hit ? hit->action : HotAction::None;
    const int index = hit ? hit->index : 0;
    if (action == g_hoverAction && index == g_hoverIndex) return;
    TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, ui.window, 0};
    TrackMouseEvent(&track);
    g_hoverAction = action;
    g_hoverIndex = index;
    RefreshHotspotUi(ui);
    if (action != HotAction::None && (ui.overlay || action != HotAction::ModalBackdrop))
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
}

void ClearHotspotHover(const HotspotUi& ui) {
    if (g_hoverAction == HotAction::None && g_hoverIndex == 0) return;
    g_hoverAction = HotAction::None;
    g_hoverIndex = 0;
    RefreshHotspotUi(ui);
}

bool HandleHotspotSetCursor(const HotspotUi& ui, LPARAM lParam, LRESULT* lpResult) {
    if (LOWORD(lParam) != HTCLIENT || g_hoverAction == HotAction::None) return false;
    if (!ui.overlay && g_hoverAction == HotAction::ModalBackdrop) return false;
    SetCursor(LoadCursorW(nullptr, IDC_HAND));
    *lpResult = TRUE;
    return true;
}

bool HandleHotspotPress(const HotspotUi& ui, LPARAM lParam, LRESULT* lpResult) {
    if (!ui.overlay && (g_splashActive || g_bootAnimating)) return false;
    const Hotspot* hit = FindHotspotIn(*ui.hotspots, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
    if (!ui.overlay && hit && hit->action == HotAction::FormQuality) {
        KillFormFocus();
        g_qualityDrag = true;
        SetCapture(ui.window);
        g_form.quality = hit->index;
        RefreshHotspotUi(ui);
        *lpResult = 0;
        return true;
    }
    if (hit) {
        g_pressedAction = hit->action;
        g_pressedIndex = hit->index;
        if (!ui.overlay) KillFormFocus();
        RefreshHotspotUi(ui);
        *lpResult = 0;
        return true;
    }
    if (!ui.overlay) {
        g_pressedAction = HotAction::None;
        g_pressedIndex = 0;
    }
    return false;
}

bool HandleHotspotRelease(const HotspotUi& ui, LPARAM lParam, LRESULT* lpResult) {
    if (!ui.overlay && (g_splashActive || g_bootAnimating)) return false;
    if (g_pressedAction == HotAction::None) return false;
    const HotAction action = g_pressedAction;
    const int index = g_pressedIndex;
    g_pressedAction = HotAction::None;
    g_pressedIndex = 0;
    const Hotspot* hit = FindHotspotIn(*ui.hotspots, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
    if (hit && hit->action == action && hit->index == index) PerformAction(action, index);
    else if (ui.overlay || ui.window) RefreshHotspotUi(ui);
    *lpResult = 0;
    return true;
}

LRESULT CALLBACK OverlayWndProc(HWND hWnd, HEXDUI hExDui, INT uMsg, WPARAM wParam, LPARAM lParam,
                                LRESULT* lpResult) {
    if (uMsg == WM_MOUSEWHEEL && ScrollDevices(wParam, lParam)) {
        *lpResult = 0;
        return 1;
    }
    (void)hExDui;
    if (uMsg == WM_NCHITTEST) {
        POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        ScreenToClient(hWnd, &point);
        *lpResult = InFloatingSidebar(point) ? HTCLIENT : HTTRANSPARENT;
        return 1;
    }
    if (uMsg == WM_ERASEBKGND) {
        HEXCANVAS canvas = static_cast<HEXCANVAS>(static_cast<SIZE_T>(wParam));
        RECT client{};
        GetClientRect(hWnd, &client);
        DrawOverlayContent(canvas, client);
        *lpResult = 1;
        return 1;
    }
    if (uMsg == WM_MOUSEACTIVATE) {
        *lpResult = MA_NOACTIVATE;
        return 1;
    }
    const HotspotUi ui{hWnd, &g_overlayHotspots, true};
    if (uMsg == WM_MOUSEMOVE) {
        UpdateHotspotHover(ui, lParam);
        return 0;
    }
    if (uMsg == WM_MOUSELEAVE) {
        ClearHotspotHover(ui);
        return 0;
    }
    if (uMsg == WM_SETCURSOR) {
        return HandleHotspotSetCursor(ui, lParam, lpResult) ? 1 : 0;
    }
    if (uMsg == WM_LBUTTONDOWN || uMsg == WM_LBUTTONDBLCLK) {
        return HandleHotspotPress(ui, lParam, lpResult) ? 1 : 0;
    }
    if (uMsg == WM_LBUTTONUP) {
        return HandleHotspotRelease(ui, lParam, lpResult) ? 1 : 0;
    }
    return 0;
}

bool InsideSquircle(float x, float y, float w, float h, float r) {
    if (x < 0.0f || y < 0.0f || x > w || y > h) return false;
    float dx = 0.0f;
    float dy = 0.0f;
    if (x < r) dx = r - x;
    else if (x > w - r) dx = x - (w - r);
    if (y < r) dy = r - y;
    else if (y > h - r) dy = y - (h - r);
    if (dx <= 0.0f || dy <= 0.0f) return true;
    return std::pow(dx / r, kSquircleExponent) + std::pow(dy / r, kSquircleExponent) <= 1.0f;
}

float WindowCornerRadius() {
    const float scale = g_mainWindow ? static_cast<float>(GetDpiForWindow(g_mainWindow)) / 96.0f : 1.0f;
    return static_cast<float>(kWindowRadius) * scale;
}

float WindowCornerExtent(int w, int h, float radius) {
    return std::min(SquircleCornerExtent(radius), static_cast<float>(std::min(w, h)) * 0.5f);
}

bool InFloatingSidebar(POINT point) {
    RECT client{};
    if (!g_sessionFullscreen || !g_fullscreenSidebarVisible || !g_overlayWindow ||
        !IsWindowVisible(g_overlayWindow) || !GetClientRect(g_overlayWindow, &client)) return false;
    const float r = WindowCornerExtent(client.right, client.bottom, WindowCornerRadius());
    return InsideSquircle(point.x + 0.5f, point.y + 0.5f, static_cast<float>(client.right),
                          static_cast<float>(client.bottom), r);
}

void ReleaseShadowOverlay() {
    if (g_shadowOverlay) {
        g_shadowOverlay->Release();
        g_shadowOverlay = nullptr;
    }
    g_shadowOverlayW = 0;
    g_shadowOverlayH = 0;
    g_shadowOverlayRadius = 0.0f;
}

void ReleaseCornerMask() {
    if (g_cornerMask) {
        g_cornerMask->Release();
        g_cornerMask = nullptr;
    }
    g_cornerMaskW = 0;
    g_cornerMaskH = 0;
    g_cornerMaskRadius = 0.0f;
}

void DestroyCornerMask() {
    ReleaseCornerMask();
    ReleaseShadowOverlay();
}

ID2D1Bitmap* EnsureCornerMask(ID2D1DeviceContext* ctx, int w, int h, float radius) {
    if (!ctx || w <= 0 || h <= 0) return nullptr;
    const float r = WindowCornerExtent(w, h, radius);
    if (g_cornerMask && g_cornerMaskW == w && g_cornerMaskH == h && g_cornerMaskRadius == r) {
        return g_cornerMask;
    }
    ReleaseCornerMask();

    const size_t pitch = static_cast<size_t>(w) * 4;

    std::vector<unsigned char> pixels(pitch * static_cast<size_t>(h), 0xFF);
    // 仅四个圆角区域需要按覆盖率计算，其余像素保持完全不透明。
    const int cr = static_cast<int>(std::ceil(r));
    const int corners[4][2] = {{0, 0}, {w - cr, 0}, {0, h - cr}, {w - cr, h - cr}};
    for (const auto& corner : corners) {
        const int x0 = std::max(0, corner[0]);
        const int y0 = std::max(0, corner[1]);
        const int x1 = std::min(w, corner[0] + cr);
        const int y1 = std::min(h, corner[1] + cr);
        for (int py = y0; py < y1; ++py) {
            for (int px = x0; px < x1; ++px) {
                int hits = 0;
                for (int sy = 0; sy < 4; ++sy) {
                    for (int sx = 0; sx < 4; ++sx) {
                        const float fx = static_cast<float>(px) + (static_cast<float>(sx) + 0.5f) * 0.25f;
                        const float fy = static_cast<float>(py) + (static_cast<float>(sy) + 0.5f) * 0.25f;
                        if (InsideSquircle(fx, fy, static_cast<float>(w), static_cast<float>(h), r)) ++hits;
                    }
                }
                const unsigned char a = static_cast<unsigned char>((hits * 255 + 8) / 16);
                unsigned char* p = pixels.data() + static_cast<size_t>(py) * pitch + static_cast<size_t>(px) * 4;
                p[0] = a;
                p[1] = a;
                p[2] = a;
                p[3] = a;  // BGRA 预乘白色
            }
        }
    }

    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    ID2D1Bitmap* mask = nullptr;
    if (FAILED(ctx->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(w), static_cast<UINT32>(h)), pixels.data(),
                                 static_cast<UINT32>(pitch), &props, &mask))) {
        return nullptr;
    }
    g_cornerMask = mask;
    g_cornerMaskW = w;
    g_cornerMaskH = h;
    g_cornerMaskRadius = r;
    return g_cornerMask;
}

// 1px 内描边叠层：与窗口遮罩使用同一超椭圆轮廓，按覆盖率预生成带抗锯齿的像素。
ID2D1Bitmap* EnsureShadowOverlay(ID2D1DeviceContext* ctx, int w, int h, float radius) {
    if (!ctx || w <= 0 || h <= 0) return nullptr;
    const float r = WindowCornerExtent(w, h, radius);
    if (g_shadowOverlay && g_shadowOverlayW == w && g_shadowOverlayH == h &&
        g_shadowOverlayRadius == r) {
        return g_shadowOverlay;
    }
    ReleaseShadowOverlay();

    const size_t pitch = static_cast<size_t>(w) * 4;
    std::vector<unsigned char> pixels(pitch * static_cast<size_t>(h), 0);
    constexpr float kShadowAlpha = 60.0f / 255.0f;
    auto writePixel = [&](int px, int py, float cov) {
        if (px < 0 || py < 0 || px >= w || py >= h) return;
        if (cov < 0.0f) cov = 0.0f;
        if (cov > 1.0f) cov = 1.0f;
        const float a = cov * kShadowAlpha;
        unsigned char* p = pixels.data() + static_cast<size_t>(py) * pitch + static_cast<size_t>(px) * 4;
        p[0] = static_cast<unsigned char>(std::lround(42.0f * a));
        p[1] = static_cast<unsigned char>(std::lround(23.0f * a));
        p[2] = static_cast<unsigned char>(std::lround(15.0f * a));
        p[3] = static_cast<unsigned char>(std::lround(255.0f * a));
    };

    const int cr = std::min(static_cast<int>(std::ceil(r)) + 1, std::min(w, h) / 2);
    if (cr > 0) {
        // 四条直边：紧贴最外一圈 1px 像素。
        for (int x = cr; x < w - cr; ++x) {
            writePixel(x, 0, 1.0f);
            writePixel(x, h - 1, 1.0f);
        }
        for (int y = cr; y < h - cr; ++y) {
            writePixel(0, y, 1.0f);
            writePixel(w - 1, y, 1.0f);
        }

        // 四角：外轮廓覆盖率减去内缩 1px 后的轮廓覆盖率，得到 1px 环带。
        const float rInner = std::max(0.0f, r - 1.0f / SquircleCornerExtent(1.0f));
        const int corners[4][2] = {{0, 0}, {w - cr, 0}, {0, h - cr}, {w - cr, h - cr}};
        const float fw = static_cast<float>(w);
        const float fh = static_cast<float>(h);
        for (const auto& corner : corners) {
            const int x0 = std::max(0, corner[0]);
            const int y0 = std::max(0, corner[1]);
            const int x1 = std::min(w, corner[0] + cr);
            const int y1 = std::min(h, corner[1] + cr);
            for (int py = y0; py < y1; ++py) {
                for (int px = x0; px < x1; ++px) {
                    int outer = 0;
                    int inner = 0;
                    for (int sy = 0; sy < 8; ++sy) {
                        for (int sx = 0; sx < 8; ++sx) {
                            const float fx = static_cast<float>(px) + (static_cast<float>(sx) + 0.5f) * 0.125f;
                            const float fy = static_cast<float>(py) + (static_cast<float>(sy) + 0.5f) * 0.125f;
                            if (InsideSquircle(fx, fy, fw, fh, r)) ++outer;
                            if (rInner > 0.0f) {
                                if (InsideSquircle(fx - 1.0f, fy - 1.0f, fw - 2.0f, fh - 2.0f, rInner)) ++inner;
                            } else if (fx >= 1.0f && fx <= fw - 1.0f && fy >= 1.0f && fy <= fh - 1.0f) {
                                ++inner;
                            }
                        }
                    }
                    if (outer > inner) {
                        writePixel(px, py, static_cast<float>(outer - inner) / 64.0f);
                    }
                }
            }
        }
    }

    D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
        D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
    ID2D1Bitmap* overlay = nullptr;
    if (FAILED(ctx->CreateBitmap(D2D1::SizeU(static_cast<UINT32>(w), static_cast<UINT32>(h)), pixels.data(),
                                 static_cast<UINT32>(pitch), &props, &overlay))) {
        return nullptr;
    }
    g_shadowOverlay = overlay;
    g_shadowOverlayW = w;
    g_shadowOverlayH = h;
    g_shadowOverlayRadius = r;
    return g_shadowOverlay;
}

// 主窗口和全屏浮栏共用同一套内描边和四角遮罩。
void DrawRoundedWindowEdges(HEXCANVAS canvas, const RECT& client) {
    auto* ctx = static_cast<ID2D1DeviceContext*>(_canvas_getcontext(canvas, CANVAS_DX_D2DCONTEXT));
    if (!ctx) return;
    const float radius = WindowCornerRadius();
    const int w = client.right, h = client.bottom;
    if (w <= 0 || h <= 0) return;
    // Only the corners vary in two dimensions. Keep a single texel between
    // them to stretch along each straight edge. Tiny windows use exact sizes.
    const int corner = static_cast<int>(std::ceil(WindowCornerExtent(w, h, radius))) + 1;
    const int tw = std::min(w, 2 * corner + 1), th = std::min(h, 2 * corner + 1);
    auto* edge = EnsureShadowOverlay(ctx, tw, th, radius);
    auto* mask = EnsureCornerMask(ctx, tw, th, radius);
    if (tw == w && th == h) {
        if (edge) ctx->DrawImage(edge);
        if (mask) ctx->DrawImage(mask, nullptr, nullptr, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR,
                                 D2D1_COMPOSITE_MODE_DESTINATION_IN);
        return;
    }
    const int x = std::min(corner, w / 2), y = std::min(corner, h / 2);
    auto blit = [&](int dx, int dy, int dw, int dh, int sx, int sy, int sw, int sh, bool clipCorner) {
        if (dw <= 0 || dh <= 0) return;
        const auto dest = D2D1::RectF(dx, dy, dx + dw, dy + dh);
        const auto src = D2D1::RectF(sx, sy, sx + sw, sy + sh);
        if (edge) ctx->DrawBitmap(edge, dest, 1.0f, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, src);
        if (clipCorner && mask) {
            const auto offset = D2D1::Point2F(dx, dy);
            ctx->PushAxisAlignedClip(dest, D2D1_ANTIALIAS_MODE_ALIASED);
            ctx->DrawImage(mask, &offset, &src, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR,
                           D2D1_COMPOSITE_MODE_DESTINATION_IN);
            ctx->PopAxisAlignedClip();
        }
    };
    for (int j : {0, 1}) {
        for (int i : {0, 1})
            blit(i*(w-x), j*(h-y), x, y, i*(tw-x), j*(th-y), x, y, true);
        blit(x, j*(h-1), w-2*x, 1, x, j*(th-1), 1, 1, false);
        blit(j*(w-1), y, 1, h-2*y, j*(tw-1), y, 1, 1, false);
    }
}

// A separate, non-activating ExDUIR surface also works above the remote frame.
HWND g_noticeWindow = nullptr;
std::wstring g_noticeText;

LRESULT CALLBACK NoticeProc(HWND window, HEXDUI, INT msg, WPARAM w, LPARAM, LRESULT* result) {
    if (msg == WM_ERASEBKGND) {
        const auto canvas = static_cast<HEXCANVAS>(w);
        RECT area{};
        GetClientRect(window, &area);
        _canvas_clear(canvas, 0);
        DrawCard(canvas, area);
        Icon(canvas, L"alert", 16, 16, 18, kDanger);
        Label(canvas, g_fontBody, kTextTitle, g_noticeText.c_str(), {44, 0, area.right-12, area.bottom});
        *result = 1;
        return 1;
    }
    if (msg == WM_LBUTTONUP || (msg == WM_TIMER && w == 0x4D61)) {
        KillTimer(window, 0x4D61);
        ShowWindow(window, SW_HIDE);
        *result = 0;
        return 1;
    }
    if (msg == WM_DESTROY) g_noticeWindow = nullptr;
    return 0;
}

void ShowNotice(const std::wstring& text) {
    constexpr int width = 374, height = 50;
    g_noticeText = text;
    if (!g_noticeWindow) {
        g_noticeWindow = Ex_WndCreate(g_mainWindow, L"Ex_DirectUI", L"", 0, 0, width, height,
                                      WS_POPUP, WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE);
        if (!g_noticeWindow) return;
        if (!Ex_DUIBindWindowEx(g_noticeWindow, 0, WINDOW_STYLE_NOSHADOW | WINDOW_STYLE_DIRECT_BACKGROUND,
                                0, NoticeProc)) {
            DestroyWindow(g_noticeWindow);
            g_noticeWindow = nullptr;
            return;
        }
    }
    MONITORINFO monitor{sizeof(monitor)};
    GetMonitorInfoW(MonitorFromWindow(g_mainWindow, MONITOR_DEFAULTTONEAREST), &monitor);
    const RECT& work = monitor.rcWork;
    RECT owner{};
    GetWindowRect(g_mainWindow, &owner);
    const int x = std::clamp<LONG>((owner.left+owner.right-width)/2, work.left, std::max(work.left,work.right-width));
    const int y = std::clamp<LONG>(owner.top+60, work.top, std::max(work.top,work.bottom-height));
    Ex_DUISetLong(Ex_DUIFromWindow(g_noticeWindow), ENGINE_LONG_CRBKG, 0);
    SetWindowPos(g_noticeWindow, HWND_TOPMOST, x, y, width, height, SWP_SHOWWINDOW | SWP_NOACTIVATE);
    UpdateWindow(g_noticeWindow);
    SetTimer(g_noticeWindow, 0x4D61, 4200, nullptr);
}

void DrawSelectionPanel(HEXCANVAS canvas, const RECT& client) {
    const auto& dlg = g_picker;
    const int count = static_cast<int>(dlg.rows.size());
    const int first = dlg.page * SelectionPanel::pageSize;
    const int visible = std::min(count - first, SelectionPanel::pageSize);
    const int height = 210 + 44 * std::clamp(count, 2, SelectionPanel::pageSize);
    const int x = (client.right - 492) / 2;
    const int y = (client.bottom - height) / 2;
    const int l = x + 24, r = x + 468, bottom = y + height;
    const RECT card{x, y, x + 492, bottom};
    g_hotspots.clear();
    FillBox(canvas, ExARGB(15, 23, 42, 94), client);
    AddHotspot(client, HotAction::ModalBackdrop);
    FillRounded(canvas, ExARGB(15, 23, 42, 28), {x-5, y-2, x+497, bottom+8}, 19);
    DrawCard(canvas, card);
    AddHotspot(card, HotAction::ModalBackdrop, 1);
    Label(canvas, g_fontSectionBig, kTextTitle, dlg.usb ? L"选择 USB 设备" : L"选择共享文件夹",
          {l, y+17, r-90, y+47});
    DrawGhostButton(canvas, {r-74, y+16, r, y+48}, L"刷新", kPrimary, HotAction::PickerRefresh,
                    0, kPrimarySoft, L"refresh");
    Label(canvas, g_fontCaption, kTextMuted, dlg.usb ? L"仅列出无需驱动即可透传的 WinUSB、HID 与串口设备。"
          : dlg.folder.empty() ? L"此电脑" : dlg.folder.c_str(), {l, y+48, r, y+70},
          DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_PATH_ELLIPSIS);
    LineH(canvas, kDivider, l, r, y+81);
    int selected = 0;
    for (const auto& row : dlg.rows) {
        if (row.kind == UsbDriverKind::Serial) {
            if (dlg.draft.HasPort(row.id)) ++selected;
        } else if (row.id.size() == 9 && dlg.draft.ids.find(row.id) != std::wstring::npos) {
            ++selected;
        }
    }
    if (dlg.usb) {
        const auto heading = L"本机设备  ·  已选 " + std::to_wstring(selected) + L" 种";
        Label(canvas, g_fontCaptionBold, kTextMuted, heading.c_str(), {l, y+87, r-130, y+111});
        Label(canvas, g_fontCaptionBold, kTextMuted, L"驱动  /  标识", {r-130, y+87, r-10, y+111},
              DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    } else if (!dlg.folder.empty()) {
        DrawGhostButton(canvas, {l, y+84, l+96, y+112}, L"上一级", kPrimary,
                        HotAction::PickerUp, 0, kPrimarySoft, L"chevron-left");
    } else Label(canvas, g_fontCaptionBold, kTextMuted, L"驱动器", {l, y+87, r, y+111});
    if (!count) {
        Label(canvas, g_fontBody, kTextMuted, dlg.scanning ? L"正在读取…" :
              dlg.usb ? L"未发现可透传的 USB 设备，插入后点击刷新" :
              !dlg.error.empty() ? dlg.error.c_str() : L"没有子文件夹", {l, y+112, r, y+200},
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
    for (int i = 0; i < visible; ++i) {
        const auto& item = dlg.rows[first+i];
        const int top = y+114+i*44;
        const RECT row{l, top, r, top+40};
        if (!dlg.usb) {
            if (IsHover(HotAction::PickerItem, first+i)) FillRounded(canvas, kRowHover, row, 8);
            Label(canvas, g_fontBody, kTextBody, item.name.c_str(), {l+10, top, r-36, top+40},
                  DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            Icon(canvas, L"chevron-right", r-26, top+12, 16, kTextMuted);
            AddHotspot(row, HotAction::PickerItem, first+i);
            continue;
        }
        const bool checked = item.kind == UsbDriverKind::Serial
                                 ? dlg.draft.HasPort(item.id)
                                 : (item.id.size() == 9 && dlg.draft.ids.find(item.id) != std::wstring::npos);
        const bool disabled = !checked && (!item.online || selected >= 32);
        if (checked) FillRounded(canvas, kPrimarySoft, row, 8);
        if (!disabled) DrawCheckRow(canvas, row, L"", checked, HotAction::PickerItem, first+i);
        else RoundedBox(canvas, kSectionBg, kDivider, {l+2, top+11, l+20, top+29}, 5);
        const EXARGB color = !item.online || disabled ? kTextMuted : checked ? kPrimary : kTextTitle;
        Label(canvas, g_fontBody, color, item.name.c_str(), {l+32, top, r-146, top+40},
              DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        const EXARGB kindColor = !item.online || disabled ? kTextMuted : checked ? kPrimary : kTextBody;
        Label(canvas, g_fontCaptionBold, kindColor, UsbDriverLabel(item.kind),
              {r-140, top+4, r-10, top+21}, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
        Label(canvas, g_fontCaption, kTextMuted, item.id.c_str(), {r-140, top+19, r-10, top+37},
              DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
    }
    Label(canvas, g_fontCaption, kTextMuted, dlg.usb ? L"HID 不含键鼠；串口以 COM 端口共享。仅向可信电脑共享。"
          : L"远端可读写所选目录，所有开启文件共享的连接共用此目录。",
          {l, bottom-88, r, bottom-65});
    LineH(canvas, kDivider, l, r, bottom-60);
    if (dlg.Pages() > 1) {
        const auto page = std::to_wstring(dlg.page+1) + L" / " + std::to_wstring(dlg.Pages());
        Label(canvas, g_fontCaptionBold, kTextBody, page.c_str(), {l+32, bottom-47, l+102, bottom-15},
              DT_CENTER | DT_VCENTER | DT_SINGLELINE);
        for (int dir : {-1, 1}) {
            const int left = dir < 0 ? l : l+102;
            const RECT btn{left, bottom-47, left+32, bottom-15};
            const bool active = dlg.page+dir >= 0 && dlg.page+dir < dlg.Pages();
            if (active) {
                if (IsHover(HotAction::PickerPage, dir)) FillRounded(canvas, kGhostHover, btn, 8);
                AddHotspot(btn, HotAction::PickerPage, dir);
            }
            Icon(canvas, dir < 0 ? L"chevron-left" : L"chevron-right", left+8, bottom-39, 16,
                 active ? kTextBody : kInputBorder);
        }
    }
    DrawSecondaryButton(canvas, {r-178, bottom-48, r-94, bottom-14}, L"取消", HotAction::PickerCancel);
    const RECT ok{r-84, bottom-48, r, bottom-14};
    if (dlg.usb || (!dlg.folder.empty() && dlg.error.empty()))
        DrawPrimaryButton(canvas, ok, L"确定", HotAction::PickerApply);
    else {
        FillRounded(canvas, kSectionBg, ok, 10);
        Label(canvas, g_fontBodyBold, kTextFaint, L"确定", ok, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    }
}

void DrawDisconnectConfirm(HEXCANVAS canvas, const RECT& client) {
    if (!g_confirmDisconnect) return;
    RECT full{0, 0, client.right, client.bottom};
    FillBox(canvas, ExARGB(15, 23, 42, 105), full);
    AddHotspot(full, HotAction::ModalBackdrop);

    const int cardW = 392;
    const int cardH = 196;
    const int cx = (client.left + client.right) / 2;
    const int cy = (client.top + client.bottom) / 2;
    RECT card{cx - cardW / 2, cy - cardH / 2, cx + cardW / 2, cy + cardH / 2};
    FillRounded(canvas, ExARGB(15, 23, 42, 34), RECT{card.left - 6, card.top - 2, card.right + 6, card.bottom + 10}, 20.0f);
    DrawCard(canvas, card);

    Dot(canvas, kDangerSoft, card.left + 42, card.top + 42, 20);
    Icon(canvas, L"power", card.left + 32, card.top + 32, 20, kDanger);
    RECT titleRc{card.left + 72, card.top + 20, card.right - 24, card.top + 48};
    Label(canvas, g_fontSectionBig, kTextTitle, L"断开远程连接", titleRc);

    std::wstring name = Current().title;
    if (g_confirmDevice >= 0 && g_confirmDevice < static_cast<int>(g_devices.size())) {
        name = g_devices[g_confirmDevice].name;
    }
    const std::wstring message = L"确定要断开与「" + name + L"」的远程连接吗？";
    RECT msgRc{card.left + 24, card.top + 72, card.right - 24, card.top + 124};
    Label(canvas, g_fontBody, kTextMuted, message.c_str(), msgRc, DT_LEFT | DT_WORDBREAK);

    const int btnTop = card.bottom - 24 - 38;
    RECT cancelRc{card.right - 24 - 108 - 10 - 92, btnTop, card.right - 24 - 108 - 10, btnTop + 38};
    DrawSecondaryButton(canvas, cancelRc, L"取消", HotAction::ConfirmCancel);
    RECT okRc{card.right - 24 - 108, btnTop, card.right - 24, btnTop + 38};
    EXARGB okColor = kDanger;
    if (IsPressed(HotAction::ConfirmDisconnect)) okColor = ExARGB(153, 27, 27, 255);
    else if (IsHover(HotAction::ConfirmDisconnect)) okColor = ExARGB(185, 28, 28, 255);
    FillRounded(canvas, okColor, okRc, 10);
    Label(canvas, g_fontBodyBold, kWhite, L"断开连接", okRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    AddHotspot(okRc, HotAction::ConfirmDisconnect);
}

constexpr int kSplashTileSize = 112;

void DrawSplash(HEXCANVAS canvas, const RECT& client) {
    const int cx = (client.left + client.right) / 2;
    const int cy = (client.top + client.bottom) / 2;
    CircleBox(canvas, kWhite, kCardBorder, cx, cy, kSplashTileSize / 2);
    Icon(canvas, L"logo", cx - kSplashLogoSize / 2, cy - kSplashLogoSize / 2, kSplashLogoSize, kPrimary);
}

double SmoothStep(double t) {
    t = std::clamp(t, 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

void DrawBootBackdrop(HEXCANVAS canvas, const RECT& client) {
    if (g_bootExpansion >= 1.0f) {
        _canvas_clear(canvas, kWhite);
        return;
    }
    _canvas_clear(canvas, 0);
    const float cx = client.right * 0.5f;
    const float cy = client.bottom * 0.5f;
    const float start = kSplashTileSize * 0.5f;
    const float radius = start + (std::hypot(cx, cy) + 4.0f - start) * g_bootExpansion;
    FillCircleBox(canvas, kWhite, kCardBorder, cx, cy, radius);
}

void DrawBootLogo(HEXCANVAS canvas, int w, int h) {
    if (!g_bootLogoAlpha) return;
    const int left = (w - kSplashLogoSize) / 2;
    const int top = (h - kSplashLogoSize) / 2;
    _canvas_alphablend(canvas, g_bootLogoCanvas, left, top, left + kSplashLogoSize, top + kSplashLogoSize,
                       0, 0, kSplashLogoSize, kSplashLogoSize, g_bootLogoAlpha);
}

void DestroyBootCanvas() {
    if (g_bootCanvas) {
        _canvas_destroy(g_bootCanvas);
        g_bootCanvas = 0;
    }
    g_bootCanvasW = 0;
    g_bootCanvasH = 0;
    if (g_bootLogoCanvas) {
        _canvas_destroy(g_bootLogoCanvas);
        g_bootLogoCanvas = 0;
    }
    g_bootExpansion = 0.0f;
    g_bootUiAlpha = 0;
    g_bootLogoAlpha = 255;
}

void DrawMainContent(HEXCANVAS canvas, const RECT& client, HWND hWnd) {
    _canvas_clear(canvas, kPageBg);
    g_paintedStatus.devices.clear();
    g_paintedStatus.upload.clear();
    g_paintedStatus.download.clear();
    g_paintedStatus.video.clear();
    if (!g_sessionFullscreen) DrawSidebar(canvas, client);
    if (g_page != Page::Session) {
        LineH(canvas, kDivider, ContentLeft(), client.right - kContentRight, kHeaderDividerY);
    }

    switch (g_page) {
    case Page::Remote: DrawRemotePage(canvas, client); break;
    case Page::Form: DrawFormPage(canvas, client); break;
    case Page::Session: DrawSessionPage(canvas, client); break;
    case Page::Settings: DrawSettingsPage(canvas, client); break;
    case Page::About: DrawAboutPage(canvas, client); break;
    }
    if (!g_sessionFullscreen) DrawWindowButtons(canvas, client, hWnd);
    if (g_picker.open && !g_confirmDisconnect) DrawSelectionPanel(canvas, client);
    DrawDisconnectConfirm(canvas, client);

    if (!IsZoomed(hWnd) && !g_sessionFullscreen) {
        DrawRoundedWindowEdges(canvas, client);
    }
}

void PrepareBootCanvas() {
    DestroyBootCanvas();
    RECT client{};
    GetClientRect(g_mainWindow, &client);
    const int fw = client.right - client.left;
    const int fh = client.bottom - client.top;
    if (fw <= 0 || fh <= 0) return;
    HEXCANVAS canvas = _canvas_createindependent(fw, fh, 0);
    if (!canvas) return;
    _canvas_begindraw(canvas);
    g_hotspots.clear();
    DrawMainContent(canvas, RECT{0, 0, fw, fh}, g_mainWindow);
    _canvas_enddraw(canvas);
    g_hotspots.clear();
    g_bootCanvas = canvas;
    g_bootCanvasW = fw;
    g_bootCanvasH = fh;

    // 只栅格化一次图标，渐隐期间无需逐帧创建裁剪几何和图层。
    g_bootLogoCanvas = _canvas_createindependent(kSplashLogoSize, kSplashLogoSize, 0);
    if (g_bootLogoCanvas) {
        _canvas_begindraw(g_bootLogoCanvas);
        _canvas_clear(g_bootLogoCanvas, 0);
        Icon(g_bootLogoCanvas, L"logo", 0, 0, kSplashLogoSize, kPrimary);
        _canvas_enddraw(g_bootLogoCanvas);
    }
}

// ---------------------------------------------------------------------------
// 窗口消息处理
// ---------------------------------------------------------------------------
LRESULT CALLBACK AppWndProc(HWND hWnd, HEXDUI hExDui, INT uMsg, WPARAM wParam, LPARAM lParam, LRESULT* lpResult) {
    if (uMsg == screenshot::RegistrationFailed) {
        ShowNotice(L"截图快捷键注册失败，请更换快捷键。");
        *lpResult = 0;
        return 1;
    }
    if (screenshot::recording) {
        if (uMsg == WM_KEYDOWN || uMsg == WM_SYSKEYDOWN || (uMsg == WM_KEYUP && wParam == VK_SNAPSHOT)) {
            UINT code = static_cast<UINT>(wParam);
            if (code == VK_PROCESSKEY) code = ImmGetVirtualKey(hWnd);
            const UINT mods = screenshot::Modifiers();
            if (screenshot::Valid(code, mods)) {
                if (screenshot::Assign(hWnd, code, mods)) SaveSettings();
                else ShowNotice(L"该快捷键不可用，已保留原快捷键。");
            }
            RefreshWindow(hWnd);
            *lpResult = 0;
            return 1;
        }
        if (uMsg == WM_LBUTTONDOWN || uMsg == WM_RBUTTONDOWN || (uMsg == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE)) {
            screenshot::Record(hWnd, false);
            RefreshWindow(hWnd);
        }
    }
    if (uMsg == WM_HOTKEY && wParam == screenshot::HotkeyId && screenshot::enabled && !screenshot::recording) {
        // 修饰键在热键触发前已转发给当前会话，先补发抬起避免远端卡键。
        Current().window.ReleaseHotkeyModifiers(screenshot::modifiers);
        // 全屏浮出侧栏属于主控端界面，冻结底图前先收起，保证截到的是被控设备画面本身。
        if (g_overlayWindow && IsWindowVisible(g_overlayWindow)) ShowWindow(g_overlayWindow, SW_HIDE);
        if (g_sessionFullscreen) {
            g_fullscreenSidebarVisible = false;
            g_fullscreenSidebarExpanded = false;
            g_fullscreenSidebarArmed = false;
        }
        RECT viewport{};
        const HWND remote = Current().window.CaptureFrame(viewport);
        const auto snipError = screenshot::Launch(RenderSnipIcons, remote, viewport);
        if (snipError != ERROR_SUCCESS) {
            const auto text = L"无法捕获当前桌面，错误码 " + std::to_wstring(snipError);
            ShowNotice(text);
        }
        *lpResult = 0;
        return 1;
    }
    if (uMsg == WM_DESTROY) {
        snip_close();
        UnregisterHotKey(hWnd, screenshot::HotkeyId);
    }
    if (g_picker.open && !g_confirmDisconnect) {
        if (uMsg == WM_MOUSEWHEEL) {
            g_picker.wheel += GET_WHEEL_DELTA_WPARAM(wParam);
            g_picker.Move(-g_picker.wheel / WHEEL_DELTA);
            g_picker.wheel %= WHEEL_DELTA;
            g_pressedAction = HotAction::None;
            RefreshWindow(hWnd);
            *lpResult = 0;
            return 1;
        }
        if (uMsg == WM_KEYDOWN && (wParam == VK_ESCAPE || wParam == VK_RETURN)) {
            PerformAction(wParam == VK_ESCAPE ? HotAction::PickerCancel : HotAction::PickerApply, 0);
            *lpResult = 0;
            return 1;
        }
    }
    if (uMsg == WM_MOUSEWHEEL && ScrollDevices(wParam, lParam)) {
        *lpResult = 0;
        return 1;
    }
    (void)hExDui;

    if (uMsg == WM_GETMINMAXINFO) {
        MINMAXINFO* info = reinterpret_cast<MINMAXINFO*>(lParam);
        HMONITOR monitor = MonitorFromWindow(hWnd, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{sizeof(MONITORINFO)};
        if (GetMonitorInfoW(monitor, &mi)) {
            const RECT target = g_sessionFullscreen ? mi.rcMonitor : mi.rcWork;
            info->ptMaxPosition.x = target.left - mi.rcMonitor.left;
            info->ptMaxPosition.y = target.top - mi.rcMonitor.top;
            info->ptMaxSize.x = target.right - target.left;
            info->ptMaxSize.y = target.bottom - target.top;
            info->ptMaxTrackSize.x = info->ptMaxSize.x;
            info->ptMaxTrackSize.y = info->ptMaxSize.y;
        }
        if (g_splashActive || g_bootAnimating || g_sessionFullscreen) {
            info->ptMinTrackSize.x = 1;
            info->ptMinTrackSize.y = 1;
        } else {
            info->ptMinTrackSize.x = kMinWindowWidth;
            info->ptMinTrackSize.y = kMinWindowHeight;
        }
        *lpResult = 0;
        return 1;
    }

    if (uMsg == WM_NCHITTEST) {
        if (g_splashActive || g_bootAnimating) {
            *lpResult = HTCLIENT;
            return 1;
        }
        // 窗口无系统标题栏：自行返回拖拽与缩放命中区，其余区域交还 ExDUIR 以维持输入框聚焦与悬停。
        POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
        RECT window{};
        GetWindowRect(hWnd, &window);
        if (!g_sessionFullscreen && !IsZoomed(hWnd)) {
            const bool left = pt.x < window.left + kResizeBorder;
            const int edge = Current().window.State() == RdpWindowState::Connected ? kSessionEdge : kResizeBorder;
            const bool rightEdge = pt.x >= window.right - edge;
            const bool top = pt.y < window.top + kResizeBorder;
            const bool bottom = pt.y >= window.bottom - edge;
            LRESULT code = 0;
            if (top && left) code = HTTOPLEFT;
            else if (top && rightEdge) code = HTTOPRIGHT;
            else if (bottom && left) code = HTBOTTOMLEFT;
            else if (bottom && rightEdge) code = HTBOTTOMRIGHT;
            else if (left) code = HTLEFT;
            else if (rightEdge) code = HTRIGHT;
            else if (top) code = HTTOP;
            else if (bottom) code = HTBOTTOM;
            if (code) {
                *lpResult = code;
                return 1;
            }
        }
        POINT clientPt = pt;
        ScreenToClient(hWnd, &clientPt);
        if (clientPt.y >= 0 && clientPt.y < kDragStripHeight && clientPt.x >= 0 &&
            !FindHotspot(clientPt.x, clientPt.y)) {
            *lpResult = HTCAPTION;
            return 1;
        }
        return 0;
    }

    if (uMsg == WM_SIZE || uMsg == WM_MOVE || uMsg == WM_DESTROY) CloseTip();
    if (uMsg == WM_SIZE) {
        const int width = LOWORD(lParam);
        const int height = HIWORD(lParam);
        if (wParam == SIZE_MINIMIZED) {
            // Windows 在最小化时以图标尺寸（约 160x28）发出 WM_SIZE。若交给 ExDUIR
            // 的 _wnd_wm_size，其画布和 pWnd->width_/height_ 会被改成该尺寸；还原时
            // UpdateLayeredWindow 又以这个过期尺寸回写主窗口，导致主窗口缩成标题栏、
            // 远程画面弹出窗停留在旧位置，出现画面与主窗口分离。
            if (Current().window.IsOpen()) Current().window.SetVisible(false, g_page == Page::Session);
            SyncOverlayWindow();
            *lpResult = 1;
            return 1;
        }
        if (wParam == SIZE_RESTORED && !IsZoomed(hWnd) &&
            (width < kMinWindowWidth || height < kMinWindowHeight)) {
            // 还原瞬间若仍是图标尺寸，先恢复到最近一次正常尺寸，再让 ExDUIR 处理随后
            // 到达的正常尺寸 WM_SIZE，避免按 160x28 重绘或同步远程画面几何。
            SetWindowPos(hWnd, nullptr, 0, 0, g_lastNormalWindowSize.cx, g_lastNormalWindowSize.cy,
                         SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
            *lpResult = 1;
            return 1;
        }
        if (!IsZoomed(hWnd) && !g_sessionFullscreen &&
            width >= kMinWindowWidth && height >= kMinWindowHeight) {
            g_lastNormalWindowSize = {width, height};
        }
        if (width > 0 && height > 0) {
            if (g_page == Page::Form) LayoutFormEditors();
            SyncSessionView();
        } else if (wParam == SIZE_MAXIMIZED || wParam == SIZE_RESTORED) {
            SyncSessionView();
        }
        SyncOverlayWindow();
        return 0;
    }

    if (uMsg == WM_MOVE || uMsg == WM_DISPLAYCHANGE) {
        if (g_page == Page::Form && g_form.adaptive) RefreshWindow(hWnd);
        if (Current().window.IsOpen() && !IsIconic(hWnd)) LayoutSessionWindow();
        SyncOverlayWindow();
        return 0;
    }


    if (uMsg == WM_ERASEBKGND) {
        HEXCANVAS canvas = static_cast<HEXCANVAS>(static_cast<SIZE_T>(wParam));
        RECT client{};
        GetClientRect(hWnd, &client);

        g_hotspots.clear();
        if (g_splashActive) {
            _canvas_clear(canvas, 0);
            DrawSplash(canvas, client);
            *lpResult = 1;
            return 1;
        }
        if (g_bootAnimating) {
            const int w = client.right;
            const int h = client.bottom;
            DrawBootBackdrop(canvas, client);
            DrawBootLogo(canvas, w, h);
            if (g_bootUiAlpha > 0) {
                _canvas_alphablend(canvas, g_bootCanvas, 0, 0, w, h, 0, 0, g_bootCanvasW, g_bootCanvasH,
                                   g_bootUiAlpha);
            }
            *lpResult = 1;
            return 1;
        }
        DrawMainContent(canvas, client, hWnd);

        *lpResult = 1;
        return 1;
    }

    if (g_qualityDrag && (uMsg == WM_MOUSEMOVE || uMsg == WM_LBUTTONUP || uMsg == WM_CAPTURECHANGED)) {
        if (uMsg != WM_CAPTURECHANGED) {
            const int width = std::max<int>(1, g_qualityTrack.right - g_qualityTrack.left);
            const int dx = GET_X_LPARAM(lParam) - g_qualityTrack.left;
            g_form.quality = std::clamp((4 * (dx + 1) - 1) / width, 0, 3);
        }
        if (uMsg != WM_MOUSEMOVE) {
            g_qualityDrag = false;
            if (GetCapture() == hWnd) ReleaseCapture();
            PerformAction(HotAction::FormQuality, g_form.quality);
        } else RefreshWindow(hWnd);
        *lpResult = 0;
        return 1;
    }

    // Toolbar clicks can leave the main window focused. Forward both edges to the frame.
    if (wParam == VK_ESCAPE && g_sessionFullscreen && !g_confirmDisconnect &&
        g_page == Page::Session && Current().window.IsOpen() &&
        (uMsg == WM_KEYDOWN || uMsg == WM_KEYUP || uMsg == WM_SYSKEYDOWN || uMsg == WM_SYSKEYUP)) {
        if (HWND frame = GetWindow(Current().window.Window(), GW_CHILD))
            SendMessageW(frame, uMsg, wParam, lParam);
        *lpResult = 1;
        return 1;
    }
    if (uMsg == WM_KEYDOWN && wParam == VK_ESCAPE && g_confirmDisconnect) {
        g_confirmDisconnect = false;
        g_confirmDevice = -1;
        ApplyUiChange();
        *lpResult = 1;
        return 1;
    }

    const HotspotUi ui{hWnd, &g_hotspots, false};
    if (uMsg == WM_MOUSEMOVE) {
        UpdateHotspotHover(ui, lParam);
        return 0;
    }

    if (uMsg == WM_MOUSELEAVE) {
        ClearHotspotHover(ui);
        return 0;
    }

    if (uMsg == WM_SETCURSOR) {
        return HandleHotspotSetCursor(ui, lParam, lpResult) ? 1 : 0;
    }

    if (uMsg == WM_LBUTTONDOWN || uMsg == WM_LBUTTONDBLCLK) {
        return HandleHotspotPress(ui, lParam, lpResult) ? 1 : 0;
    }

    if (uMsg == WM_LBUTTONUP) {
        return HandleHotspotRelease(ui, lParam, lpResult) ? 1 : 0;
    }

    if (uMsg == WM_TIMER && wParam == kTipTimer) {
        CheckTip();
        return 0;
    }
    if (uMsg == WM_TIMER && wParam == kFormPickerTimerId) {
        const ULONGLONG now = GetTickCount64();
        const double distance = g_formPickerAnimTarget ? 1.0 - g_formPickerAnimFrom : g_formPickerAnimFrom;
        const double duration = std::max(48.0, (g_formPickerAnimTarget ? kFormPickerAnimDurationMs : 112) * distance);
        const double t = (now - g_formPickerAnimStart) / duration;
        const double p = SmoothStep(t);
        g_formPickerAnim = g_formPickerAnimTarget
                               ? g_formPickerAnimFrom + (1.0 - g_formPickerAnimFrom) * p
                               : g_formPickerAnimFrom * (1.0 - p);
        if (t >= 1.0) {
            if (g_formPickerAnimTarget) {
                g_formPickerAnim = 1.0;
            } else {
                g_formPickerAnim = 0.0;
                g_formPicker = FormPicker::None;
            }
            KillTimer(hWnd, kFormPickerTimerId);
        }
        RefreshWindow(hWnd);
        return 0;
    }

    if (uMsg == WM_TIMER && wParam == kSidebarFadeTimerId) {
        if (g_sidebarLeaveTick) UpdateFullscreenOverlays(hWnd);
        *lpResult = 0;
        return 1;
    }
    if (uMsg == WM_TIMER && wParam == kSidebarAnimTimerId) {
        const ULONGLONG now = GetTickCount64();
        const double t = (now - g_sidebarAnimStartTick) / g_sidebarDurationMs;
        const double eased = SmoothStep(t);
        const int previousWidth = g_sidebarAnimWidth;
        g_sidebarAnimWidth =
            static_cast<int>(std::lround(g_sidebarAnimFrom + (g_sidebarAnimTo - g_sidebarAnimFrom) * eased));
        if (t >= 1.0) {
            g_sidebarAnimWidth = g_sidebarAnimTo;
            g_sidebarAnimating = false;
            KillTimer(hWnd, kSidebarAnimTimerId);
        } else if (previousWidth == g_sidebarAnimWidth) {
            return 0;
        }
        if (g_page == Page::Form) LayoutFormEditors();
        SyncSessionView();
        RefreshWindow(hWnd);
        return 0;
    }

    if (uMsg == WM_TIMER && wParam == kBootTimerId) {
        if (g_splashActive) {
            PrepareBootCanvas();
            g_splashActive = false;
            // 快照准备完毕后再计时，避免首次绘制耗时导致动画跳帧。
            g_bootStartTick = GetTickCount64();
            g_bootAnimating = g_bootCanvas && g_bootLogoCanvas &&
                              SetTimer(hWnd, kBootTimerId, kBootAnimIntervalMs, nullptr);
            if (g_bootAnimating) return 0;
        } else if (g_bootAnimating) {
            const double t = (GetTickCount64() - g_bootStartTick) / kBootDurationMs;
            if (t < 1.0 && !IsIconic(hWnd)) {
                g_bootExpansion = static_cast<float>(SmoothStep(t / 0.55));
                g_bootLogoAlpha = static_cast<int>(std::lround(255 * (1 - SmoothStep((t - 0.10) / 0.45))));
                g_bootUiAlpha = static_cast<int>(std::lround(255 * SmoothStep((t - 0.55) / 0.45)));
                RefreshWindow(hWnd);
                return 0;
            }
        } else {
            return 0;
        }
        g_bootAnimating = false;
        KillTimer(hWnd, kBootTimerId);
        DestroyBootCanvas();
        RefreshWindow(hWnd);
        return 0;
    }

    if (uMsg == WM_TIMER && wParam == kSidebarOpenTimerId) {
        KillTimer(hWnd, kSidebarOpenTimerId);
        const int index = g_pendingSidebarOpenIndex;
        g_pendingSidebarOpenIndex = -1;
        // 计时到点后清掉首击记录，之后的第二次点击按新的单击处理，不再切到会话。
        g_lastSidebarClickIndex = -1;
        g_lastSidebarClickTick = 0;
        if (index >= 0 && index < static_cast<int>(g_devices.size())) {
            const bool active = DeviceIsActive(index);
            if (!active && !(g_page == Page::Form && g_editIndex == index)) OpenForm(index);
        }
        return 0;
    }

    if (uMsg == WM_TIMER && wParam == kFormSaveTimerId) {
        KillTimer(hWnd, kFormSaveTimerId);
        if (g_formDirty) {
            SyncFormToRecord(true);
            g_formDirty = false;
        }
        return 0;
    }

    if (uMsg == WM_TIMER && wParam == kResizeTimerId) {
        KillTimer(hWnd, kResizeTimerId);
        g_resizePending = false;
        return 0;
    }

    if (uMsg == WM_TIMER && wParam == kTimerId) {
        if (snip_colors_changed()) SaveSettings();
        if (IsIconic(hWnd)) return 0;
        if (g_collapseOnFirstFrame && g_page == Page::Form && g_editIndex == Current().device && Current().window.HasDesktopFrame()) {
            g_collapseOnFirstFrame = false;
            FlushFormEdits();
            DestroyFormEditors();
            g_editIndex = -1;
            g_page = Page::Session;
            if (!g_sidebarCollapsed) {
                g_sidebarAutoCollapsed = true;
                SetSidebarCollapsed(true, true);
            }
            ApplyUiChange();
        }
        {
            // 远程画面是否超出可视区发生变化时立即刷新，及时显示/隐藏顶部“抓手”按钮。
            static bool lastOverflow = false;
            const bool overflow = g_page == Page::Session && SessionIsActive() && !g_sessionFullscreen &&
                                  Current().window.State() == RdpWindowState::Connected && Current().window.FrameExceedsViewport();
            if (overflow != lastOverflow) {
                lastOverflow = overflow;
                if (!(g_sessionFullscreen && g_page == Page::Session && SessionIsActive())) RefreshWindow(hWnd);
            }
            // 画面不再超出可视区（例如窗口被放大）时自动退出抓手模式，避免鼠标控制被悬空关闭。
            if (!overflow && Current().window.PanMode()) {
                Current().window.SetPanMode(false);
                RefreshWindow(hWnd);
            }
        }
        if (g_page == Page::Session) UpdateFullscreenOverlays(hWnd);
        if (AnyConnected()) {
            static ULONGLONG lastNetworkPaint = 0;
            if (GetTickCount64() - lastNetworkPaint >= 1000) {
                lastNetworkPaint = GetTickCount64();
                // 全屏观看时主窗口被远程画面完全遮住，不再整窗重绘，避免分层主窗口刷新干扰画面。
                if (!g_sessionFullscreen && g_paintedStatus.Changed()) RefreshWindow(hWnd);
                if (g_fullscreenSidebarVisible) RefreshOverlay();
            }
        }
        if (Current().window.State() == RdpWindowState::Connecting) {
            g_dotsPhase = (g_dotsPhase + 1) % 4;
            RefreshWindow(hWnd);
        }
        return 0;
    }

    if (uMsg == kMsgRefresh) {
        RefreshWindow(hWnd);
        *lpResult = 1;
        return 1;
    }

    if (uMsg == kMsgAsyncDone) {
        const std::unique_ptr<AsyncCall> call(reinterpret_cast<AsyncCall*>(lParam));
        call->done();
        *lpResult = 1;
        return 1;
    }

    if (uMsg == kMsgOverlayZOrder) {
        if (snip_active()) return 0;
        KeepOverlayAboveSession();
        return 0;
    }


    if (uMsg == WM_ACTIVATE && LOWORD(wParam) == WA_INACTIVE) {
        // 点击远程画面会激活承载窗口并把它升到覆盖层之上；激活完成后立即校准 Z 序。
        if (g_page == Page::Session && g_overlayWindow && IsWindowVisible(g_overlayWindow)) {
            PostMessageW(hWnd, kMsgOverlayZOrder, 0, 0);
        }
    }

    if (uMsg == kMsgSession) {
        auto* entry = g_sessions.Lookup(wParam);
        if (!entry) return 0;
        const auto st = entry->window.State();
        const bool ended = !IsLive(*entry);
        const auto status = entry->window.Status();
        if (entry == &Current() && status != entry->status && st == RdpWindowState::Connected &&
            (status.starts_with(L"USB ") || status.starts_with(L"远端未建立 USB"))) ShowNotice(status);
        if (!status.empty()) entry->status = status;
        if (entry != &Current()) {
            // A late background notification must never steal focus or exit fullscreen.
            if (ended) g_sessions.Remove(entry->device);
            if (g_fullscreenSidebarVisible) RefreshOverlay();
            if (!g_sessionFullscreen) RefreshWindow(hWnd);
            return 0;
        }
        if (ended) {
            g_confirmDisconnect = false;
            g_confirmDevice = -1;
            g_collapseOnFirstFrame = false;
            const int device = entry->device;
            const auto status = entry->status;
            const bool viewing = g_page == Page::Session;
            const bool editing = g_page == Page::Form && g_editIndex == device;
            g_sessions.Remove(device);
            if (viewing && SessionIsActive()) {
                SwitchSession(Current().device);
                return 0;
            }
            if (g_sessionFullscreen) SetSessionFullscreen(false);
            if (viewing || editing) {
                if (!editing) OpenForm(device);
                g_formError = status.empty() ? L"连接已结束" : status;
            }
        } else if (st == RdpWindowState::Connecting) {
            g_dotsPhase = 0;
        }
        ApplyUiChange();
        *lpResult = 1;
        return 1;
    }

    if (uMsg == WM_CLOSE) {
        CancelPendingSidebarOpen();
        FlushFormEdits();
        DestroyFormEditors();
        g_editIndex = -1;
        DestroyBootCanvas();
        g_sessions.CloseAll();
        SaveSettings();
        return 0;
    }

    return 0;
}

void CreateFonts() {
    // dwFontStyle 使用 FONT_STYLE_* 位标志（不是 Windows 字重数值）
    g_fontTitle       = _font_createfromfamily(kFontFamily, 22, FONT_STYLE_BOLD);
    g_fontLogo        = _font_createfromfamily(kFontFamily, 20, FONT_STYLE_BOLD);
    g_fontSection     = _font_createfromfamily(kFontFamily, 15, FONT_STYLE_BOLD);
    g_fontSectionBig  = _font_createfromfamily(kFontFamily, 18, FONT_STYLE_BOLD);
    g_fontBody        = _font_createfromfamily(kFontFamily, kBodySize, FONT_STYLE_DEFAULT);
    g_fontBodyBold    = _font_createfromfamily(kFontFamily, kBodySize, FONT_STYLE_BOLD);
    g_fontCaption     = _font_createfromfamily(kFontFamily, kCaptionSize, FONT_STYLE_DEFAULT);
    g_fontCaptionBold = _font_createfromfamily(kFontFamily, kCaptionSize, FONT_STYLE_BOLD);
    g_fontSmall       = _font_createfromfamily(kFontFamily, 10, FONT_STYLE_DEFAULT);
    g_fontMicro       = _font_createfromfamily(kFontFamily, 9, FONT_STYLE_DEFAULT);
}

void DestroyFonts() {
    HEXFONT fonts[] = {g_fontTitle, g_fontLogo,     g_fontSection, g_fontSectionBig, g_fontBody, g_fontBodyBold,
                       g_fontCaption, g_fontCaptionBold, g_fontSmall, g_fontMicro};
    for (HEXFONT font : fonts) {
        if (font) _font_destroy(font);
    }
}

} // namespace

int ExduiShell::Run() {
    HINSTANCE instance = GetModuleHandleW(nullptr);

    const HRESULT oleHr = OleInitialize(nullptr);
    (void)oleHr;

    // 主题包内嵌在 ExDUIR 头文件中
    std::vector<char> theme(Default_ext, Default_ext + Default_ext_size);
    if (!Ex_Init(instance, ENGINE_FLAG_DPI_ENABLE, 0, 0, theme.data(), theme.size(), kFontFamily, 13)) {
        OleUninitialize();
        return 1;
    }

    CreateFonts();
    LoadSettings();
    LoadDevices();
    RefreshShellIconIfExecutableChanged();

    HWND window = Ex_WndCreate(0, L"Ex_DirectUI", L"MyRDP", 0, 0, kWindowWidth, kWindowHeight, 0, 0);
    if (!window) {
        DestroyFonts();
        Ex_UnInit();
        OleUninitialize();
        return 1;
    }
    // 保留 Ex_WndCreate 默认的 WS_EX_LAYERED：分层窗口通过 UpdateLayeredWindow 按像素 alpha 合成，
    // 主窗口圆角因此可以做抗锯齿；远程画面由独立的拥有者弹出窗口承载。
    g_mainWindow = window;
    {
        HICON bigIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(101), IMAGE_ICON,
                                                      GetSystemMetrics(SM_CXICON),
                                                      GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR));
        HICON smallIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(101), IMAGE_ICON,
                                                        GetSystemMetrics(SM_CXSMICON),
                                                        GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR));
        if (bigIcon) SendMessageW(window, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(bigIcon));
        if (smallIcon) SendMessageW(window, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(smallIcon));
    }

    // 启动位置：窗口最终居中显示；先以圆形底板承载图标展示约 0.1s，再以圆形向外扩散到最终尺寸。
    {
        RECT wr{};
        GetWindowRect(window, &wr);
        const int ww = wr.right - wr.left;
        const int wh = wr.bottom - wr.top;
        RECT work{};
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        const int finalLeft = work.left + ((work.right - work.left) - ww) / 2;
        const int finalTop = work.top + ((work.bottom - work.top) - wh) / 2;
        g_splashActive = true;
        g_bootAnimating = false;
        SetWindowPos(window, nullptr, finalLeft, finalTop, ww, wh, SWP_NOZORDER | SWP_NOACTIVATE);
    }
    // 不使用 ExDUIR 自带的标题栏与关闭按钮：整个窗口由 AppWndProc 自绘并处理点击。
    // WINDOW_STYLE_MAINWINDOW 让 ExDUIR 在最后一个主窗口销毁后投递 WM_QUIT，否则进程会残留。
    HEXDUI exDui = Ex_DUIBindWindowEx(
        window, 0,
        WINDOW_STYLE_MAINWINDOW | WINDOW_STYLE_NOSHADOW | WINDOW_STYLE_DIRECT_BACKGROUND |
            WINDOW_STYLE_SIZEABLE | WINDOW_STYLE_BUTTON_MAX |
            WINDOW_STYLE_BUTTON_MIN,
        0, AppWndProc);
    g_exDui = exDui;
    // DrawRoundedWindowEdges supplies the alpha mask. The theme's extra
    // radius would force another full-size compositing layer.
    Ex_DUISetLong(exDui, ENGINE_LONG_RADIUS, 0);
    // ExDUIR 绑定窗口时仍会创建一个透明标题栏对象覆盖顶部区域，它会把自绘按钮（如右上角关闭）
    // 的点击判成 HTCAPTION 而吞掉。隐藏它，顶部区域完全交给自绘逻辑。
    if (HEXOBJ caption = static_cast<HEXOBJ>(Ex_DUIGetLong(exDui, ENGINE_LONG_OBJCAPTION))) {
        Ex_ObjShow(caption, FALSE);
    }
    Ex_DUIShowWindow(exDui, SW_SHOWNORMAL);
    if (!SetTimer(window, kBootTimerId, kSplashHoldMs, nullptr)) {
        g_splashActive = false;
        RefreshWindow(window);
    }
    if (screenshot::enabled) screenshot::Enable(window, true);
    SetTimer(window, kTimerId, 150, nullptr);

    Ex_WndMsgLoop();

    KillTimer(window, kBootTimerId);
    KillTimer(window, kSidebarAnimTimerId);
    KillTimer(window, kSidebarFadeTimerId);
    KillTimer(window, kSidebarOpenTimerId);
    KillTimer(window, kFormSaveTimerId);
    KillTimer(window, kResizeTimerId);
    KillTimer(window, kTimerId);
    FlushFormEdits();
    DestroyFormEditors();
    DestroyBootCanvas();
    g_sessions.CloseAll();
    WipeStoredSecrets();
    if (g_overlayWindow) {
        DestroyWindow(g_overlayWindow);
        g_overlayWindow = nullptr;
        g_overlayDui = 0;
    }
    DestroyIconCache();
    DestroyCornerMask();
    DestroyFonts();
    g_exDui = 0;
    g_mainWindow = nullptr;
    Ex_UnInit();
    if (SUCCEEDED(oleHr)) OleUninitialize();
    return 0;
}

} // namespace remote

#else
namespace remote {
int ExduiShell::Run() {
    return 0;
}
} // namespace remote
#endif
