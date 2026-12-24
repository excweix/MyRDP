#include "RdpFrameView.h"
#include "RdpMouseInput.h"
#include "RdpKeyboardInput.h"
#include "FrameScheduler.h"
#include "RdpDisplayProfiles.h"
#include "RdpNetworkRates.h"
#include "SnapshotPacer.h"
#include "HidReportMap.h"
#include <vector>
#include <chrono>
#include "DeviceText.h"
#include <cstdio>
#include <cstring>
#include <cstdlib>

void Check(bool condition, const char* name) {
    if (!condition) { std::fprintf(stderr, "FAIL: %s\n", name); std::exit(1); }
}

void CheckDeviceText() {
    using namespace remote;
    const std::wstring name = L"一二三四五六七";
    Check(ClampTextUnits(name + L"八", kNameMaxUnits) == name, "seven-character device name");
    Check(ClampTextUnits(std::wstring(31, L'字'), kDescMaxUnits).size() == 30, "thirty-character note");
    for (size_t i = 0; i <= name.size(); ++i) {
        auto input = name;
        input.insert(i, L"新");
        size_t caret = i + 1;
        Check(LimitDeviceEdit(name, input, caret, kNameMaxUnits) == name && caret == i,
              "reject insertion at limit without losing tail or moving caret");
    }
    size_t caret = 4;
    Check(LimitDeviceEdit(L"一二三四五六", L"一二甲乙三四五六", caret, kNameMaxUnits) == L"一二甲三四五六" &&
          caret == 3, "paste fits available space before suffix");
    caret = 8;
    Check(LimitDeviceEdit(name, L"一二新三四五六七", caret, kNameMaxUnits) == name && caret == 2,
          "retain suffix with stale caret");
    caret = 3;
    Check(LimitDeviceEdit(name, L"一二A四五六七", caret, kNameMaxUnits) == L"一二A四五六七",
          "allow selection replacement at limit");
    Check(ClampTextUnits(L"123456789012\U0001F600X", kNameMaxUnits) == L"123456789012\U0001F600",
          "keep surrogate pair intact");
    std::wstring value, unit;
    for (double scale : {1.0, 1024.0, 1048576.0, 1073741824.0}) {
        for (double rate : {0.0, 9.99, 99.94, 99.95, 99.99, 100.0, 999.49, 999.5, 1023.0}) {
            SplitTransferRate(rate * scale, value, unit);
            Check(value.size() <= (value.find(L'.') == std::wstring::npos ? 3u : 4u),
                  "sidebar rate fits three digits and decimal point");
        }
    }
    SplitTransferRate(1023 * 1024, value, unit);
    Check(value == L"1.0" && unit == L"MB/s", "promote rate before four digits");
}


static void CheckHidReportMap() {
    using namespace remote;
    // Device without Report IDs: USB 64-byte report -> Windows 65-byte buffer (leading 0x00) and back.
    std::vector<uint8_t> usbIn(64);
    for (size_t i = 0; i < usbIn.size(); ++i) usbIn[i] = static_cast<uint8_t>(i * 3 + 1);
    std::vector<uint8_t> winBuf;
    const size_t winLen = HidUsbToWinReport(false, 65, 0, usbIn.data(), usbIn.size(), winBuf);
    Check(winLen == 65 && winBuf.size() == 65 && winBuf[0] == 0 &&
          std::memcmp(winBuf.data() + 1, usbIn.data(), 64) == 0, "HidUsbToWinReport no-ID padding");

    uint8_t back[64]{};
    const size_t backLen = HidWinToUsbReport(false, winBuf.data(), static_cast<size_t>(winBuf.size()),
                                             back, sizeof(back));
    Check(backLen == 64 && std::memcmp(back, usbIn.data(), 64) == 0, "HidWinToUsbReport no-ID strip roundtrip");

    // Partial read (shorter report than caps) must strip only 1 byte and never overflow.
    std::vector<uint8_t> shortUsb(10, 0xAB);
    std::vector<uint8_t> shortWin;
    HidUsbToWinReport(false, 65, 0, shortUsb.data(), shortUsb.size(), shortWin);
    uint8_t shortBack[10]{};
    Check(HidWinToUsbReport(false, shortWin.data(), 11, shortBack, sizeof(shortBack)) == 10 &&
          std::memcmp(shortBack, shortUsb.data(), 10) == 0, "HidReportMap partial length");

    // Device WITH Report IDs: first byte is the real ID on both sides, never stripped/duplicated.
    std::vector<uint8_t> idUsb(5);
    idUsb[0] = 7;
    for (size_t i = 1; i < idUsb.size(); ++i) idUsb[i] = static_cast<uint8_t>(0x40 + i);
    std::vector<uint8_t> idWin;
    HidUsbToWinReport(true, 65, 7, idUsb.data(), idUsb.size(), idWin);
    Check(idWin.size() == 65 && idWin[0] == 7 && std::memcmp(idWin.data() + 1, idUsb.data() + 1, 4) == 0,
          "HidUsbToWinReport ID preserved");
    uint8_t idBack[64]{};
    const size_t idBackLen = HidWinToUsbReport(true, idWin.data(), idUsb.size(), idBack, sizeof(idBack));
    Check(idBackLen == 5 && std::memcmp(idBack, idUsb.data(), 5) == 0, "HidWinToUsbReport ID roundtrip");
}

static void CheckSnapshotPacer() {
    using namespace remote;
    using Clock = std::chrono::steady_clock;
    using Us = std::chrono::microseconds;
    const Clock::time_point t0{};
    const Us interval = Us{33333}; // 30 FPS
    SnapshotPacer pacer;
    pacer.Reset();
    // Idle-start burst: two immediate frames, third throttled to <= interval.
    Check(pacer.Ready(t0, interval), "pacer first frame immediate");
    pacer.Published(t0, interval);
    Check(pacer.Ready(t0 + Us{500}, interval), "pacer second burst frame immediate");
    pacer.Published(t0 + Us{500}, interval);
    Check(!pacer.Ready(t0 + Us{1000}, interval), "pacer throttles sustained flood");
    const auto wait = pacer.NextWait(interval);
    Check(wait.count() >= 1000 && wait.count() <= interval.count(), "pacer next wait within one interval");
    // Long-run average over 10s of a 1 kHz frame source converges to ~30 fps, never above maxFps.
    int published = 0;
    auto now = t0;
    for (int ms = 0; ms < 10000; ++ms) {
        now = t0 + std::chrono::milliseconds{ms};
        if (pacer.Ready(now, interval)) {
            pacer.Published(now, interval);
            ++published;
        }
    }
    Check(published >= 298 && published <= 305, "pacer average rate stays near maxFps");
    pacer.Reset();
    Check(pacer.Ready(t0 + std::chrono::seconds{20}, interval), "pacer resumes immediately after foreground reset");
    // Input echo: after the bucket is drained, an interactive token makes the next frame
    // ready at once without refilling the burst budget.
    SnapshotPacer echo;
    echo.Reset();
    echo.Published(t0, interval);
    echo.Published(t0, interval);
    Check(!echo.Ready(t0 + Us{1000}, interval), "drained pacer waits for refill");
    echo.Expedite();
    Check(echo.Ready(t0 + Us{1000}, interval), "input echo is ready immediately");
    echo.Published(t0 + Us{1000}, interval);
    Check(!echo.Ready(t0 + Us{2000}, interval), "expedite grants a single frame");
    echo.Expedite();
    echo.Expedite();
    Check(echo.Ready(t0 + Us{2000}, interval), "repeated expedite never adds more than one frame");
    echo.Published(t0 + Us{2000}, interval);
    Check(!echo.Ready(t0 + Us{2000}, interval), "bucket drains again after the echo frame");
}

int main() {
    CheckHidReportMap();
    CheckSnapshotPacer();
    CheckDeviceText();
    using namespace remote;
    static_assert(IsLockKey(VK_CAPITAL) && IsLockKey(VK_NUMLOCK) && !IsLockKey(VK_SHIFT));
    static_assert(FirstLockPress(WM_KEYDOWN, 0) && FirstLockPress(WM_SYSKEYDOWN, 0));
    static_assert(!FirstLockPress(WM_KEYUP, 0) && !FirstLockPress(WM_KEYDOWN, 1LL << 30));
    for (const int capsState : {0, 0x8001, 1, 0x8000, 0}) {
        bool sent = false;
        ReadKeyboardLocks([&](int vk) { return vk == VK_CAPITAL ? capsState : int(vk == VK_NUMLOCK); },
            [&](bool caps, bool num, bool scroll, bool kana) {
                sent = true;
                Check(caps == (capsState == 1 || capsState == 0x8001) && num && !scroll && !kana,
                      "Caps Lock sync follows the toggle bit through press and release");
            });
        Check(sent, "sends absolute state even when Caps Lock is off");
    }
    auto checkButton = [](UINT down, UINT up, UINT dbl, WORD side, UINT16 flags) {
        const WPARAM param = MAKEWPARAM(MK_CONTROL | MK_SHIFT, side);
        const auto* button = MouseButtonFor(down, param);
        Check(button && button->flags == flags && button->xButton == side &&
              MouseButtonFor(up, param) == button && MouseButtonFor(dbl, param) == button,
              "mouse press, release and second click use the same button");
    };
    checkButton(WM_LBUTTONDOWN, WM_LBUTTONUP, WM_LBUTTONDBLCLK, 0, 0x1000);
    checkButton(WM_RBUTTONDOWN, WM_RBUTTONUP, WM_RBUTTONDBLCLK, 0, 0x2000);
    checkButton(WM_MBUTTONDOWN, WM_MBUTTONUP, WM_MBUTTONDBLCLK, 0, 0x4000);
    checkButton(WM_XBUTTONDOWN, WM_XBUTTONUP, WM_XBUTTONDBLCLK, XBUTTON1, 1);
    checkButton(WM_XBUTTONDOWN, WM_XBUTTONUP, WM_XBUTTONDBLCLK, XBUTTON2, 2);
    Check(!MouseButtonFor(WM_XBUTTONDOWN, 0) && !MouseButtonFor(WM_MOUSEMOVE, MK_LBUTTON),
          "ignore invalid side buttons and movement");
    for (bool horizontal : {false, true}) {
        for (int delta : {-32768, -360, -120, -1, 0, 1, 120, 360, 32767}) {
            int total = 0;
            SendWheelSteps(horizontal, delta, [&](UINT16 flags) {
                Check((flags & ~0x1ff) == (horizontal ? 0x400 : 0x200), "wheel axis");
                const int rotation = (flags & 0xff) - (flags & 0x100);
                Check(rotation && (rotation < 0) == (delta < 0), "wheel direction");
                total += rotation;
            });
            Check(total == delta, "signed high resolution wheel rotation");
        }
    }
    constexpr auto automatic = GraphicsPolicy(0, true);
    constexpr auto classic = GraphicsPolicy(1, true);
    constexpr auto compatible = GraphicsPolicy(2, true);
    static_assert(automatic.gfx && !automatic.remoteFx && automatic.fastPath);
    static_assert(!classic.gfx && classic.remoteFx && classic.fastPath);
    static_assert(!compatible.gfx && !compatible.remoteFx && !compatible.fastPath);
    static_assert(GraphicsPolicy(0, false).gfx);
    static_assert(!GraphicsPolicy(2, true).gfx);
    const auto saver = MakeDisplayOptions(QualityPreset::DataSaver, 1920, 1080);
    Check(saver.width == 1920 && saver.height == 1080 && saver.disableWallpaper && saver.colorDepth == 16 &&
          saver.maxFps == 30, "data saver preserves resolution with responsive 30 FPS cap");
    const auto balanced = MakeDisplayOptions(QualityPreset::Balanced, 1920, 1080);
    Check(balanced.colorDepth == 32 && balanced.losslessRgb && balanced.disableDesktopComposition &&
          balanced.preferAvc420 && balanced.maxFps == 60 && !balanced.disableWallpaper,
          "balanced uses 32-bit lossless GFX with 60 FPS ceiling, AVC420 preference and wallpaper preserved");
    Check(saver.preferAvc420, "data saver prefers AVC420");
    Check(MakeDisplayOptions(QualityPreset::Sharp, 1920, 1080).colorDepth == 32, "sharp depth");
    for (unsigned depth : {16u, 24u, 32u}) {
        RdpCustomQuality custom;
        custom.colorDepth = depth;
        Check(MakeDisplayOptions(QualityPreset::Custom, 1920, 1080, custom).colorDepth == depth,
              "custom depth reaches display options");
    }
    Check(saver.disableAnimations && MakeDisplayOptions(QualityPreset::Balanced, 1920, 1080).disableAnimations,
          "lower quality presets suppress animations");
    const auto sharp = MakeDisplayOptions(QualityPreset::Sharp, 1920, 1080);
    Check(!sharp.disableAnimations && !sharp.disableDesktopComposition && !sharp.preferAvc420 &&
          sharp.maxFps == 120 && sharp.minFps == 30,
          "sharp permits desktop effects, 4:4:4 chroma and 120 FPS low-latency ceiling");
    for (unsigned fps : {15u, 30u, 60u}) {
        RdpCustomQuality custom;
        custom.maxFps = fps;
        custom.fontSmoothing = fps != 30;
        const auto display = MakeDisplayOptions(QualityPreset::Custom, 1920, 1080, custom);
        Check(display.maxFps == fps && display.disableFontSmoothing == !custom.fontSmoothing,
              "device frame limit and font smoothing");
        const auto preset = MakeDisplayOptions(QualityPreset::Balanced, 1920, 1080, custom);
        Check(preset.maxFps == 60 && !preset.disableFontSmoothing, "preset ignores device overrides");
    }
    DisplayRate rate;
    Check(rate.Painted(1, 1000) && !rate.Painted(1, 1010), "repaint does not count twice");
    for (unsigned i = 2; i <= 60; ++i) rate.Painted(i, 1000 + (i-1)*16);
    Check(rate.Fps(1999) == 60 && rate.Fps(2000) == 59 && rate.Fps(3000) == 0,
          "rolling display FPS expires while desktop stays still");
    PendingDamage dirty;
    dirty.Add({1,2,4,5}, 32, 16);
    dirty.Add({10,1,12,4}, 32, 16);
    Check(dirty.pending && dirty.region.left == 1 && dirty.region.top == 1 &&
          dirty.region.right == 12 && dirty.region.bottom == 5, "merge deferred changes");
    dirty.Add({}, 32, 16);
    Check(dirty.region.left == 0 && dirty.region.right == 32 && dirty.region.bottom == 16,
          "unknown damage falls back to entire frame");
    FrameScheduler scheduler(60);
    Check(scheduler.SnapshotInterval().count() == 16666, "60 FPS snapshot cadence");
    scheduler.SetMaxFps(15);
    Check(scheduler.SnapshotInterval().count() == 66666, "15 FPS snapshot cadence");
    int notifications = 0;
    for (unsigned i = 1; i <= 10000; ++i) {
        DirtyFrame f;
        f.sequence = i;
        notifications += scheduler.Submit(std::move(f));
    }
    auto last = scheduler.TakeForRender();
    Check(notifications == 1 && scheduler.DroppedFrames() == 9999 && last && last->sequence == 10000,
          "burst posts once and preserves final frame");
    Check(scheduler.Submit({}), "consumer rearms notification");
    Check(scheduler.TakeForRender().has_value(), "last paced snapshot needs no polling timer");
    scheduler.Reset();
    Check(!scheduler.TakeForRender() && !scheduler.DroppedFrames(), "disconnect clears pending frame");
    DirtyFrame first, second;
    first.width = second.width = 1920;
    first.height = second.height = 1080;
    first.damage = {10, 20, 30, 40};
    second.damage = {200, 5, 210, 10};
    scheduler.Submit(first);
    scheduler.Submit(second);
    Check(scheduler.TakeForRender()->damage == FrameRegion{10, 5, 210, 40},
          "replaced frame damage reaches the paint window");
    scheduler.Reset();
    scheduler.Submit(first);
    scheduler.PauseDelivery();
    Check(scheduler.TakeForRender().has_value(), "pause retains first frame for connection UI");
    scheduler.Submit(second);
    scheduler.PauseDelivery();
    Check(!scheduler.TakeForRender() && scheduler.Submit(first), "pause drops redundant snapshot, resume wakes UI");
    FrameBufferPool snapshots;
    std::uint8_t source[32][68]{};
    std::shared_ptr<std::uint8_t> held[2];
    std::size_t total = 0;
    for (int i = 0; i < 10000; ++i) {
        const std::size_t y = i % 32;
        std::memset(source[y] + 8, i & 255, 16);
        std::size_t copied = 0;
        auto snap = snapshots.Snapshot(source[0], 16, 32, 68, {2, y, 6, y + 1}, &copied);
        total += copied;
        for (int row = 0; row < 32; ++row)
            Check(!std::memcmp(source[row], snap.get() + row * 64, 64), "damage includes skipped changes");
        held[i % 2] = std::move(snap);
    }
    Check(snapshots.RetainedBytes() == 3*2048, "three slots under consumer lag");
    held[0].reset();
    held[1].reset();
    snapshots.TrimOverflow(std::chrono::steady_clock::now() + std::chrono::seconds(3));
    Check(snapshots.RetainedBytes() == 2*2048, "retire idle overflow slot");
    Check(total < 10000 * 2048 / 10, "partial copies reduce traffic");
    std::printf("snapshot bytes: %zu vs %u full\n", total, 10000 * 2048);
    std::size_t resizedBytes = 0;
    auto resized = snapshots.Snapshot(source[0], 8, 64, 34, {1, 1, 2, 2}, &resizedBytes);
    Check(resized && resizedBytes == 2048, "same byte count resize needs a complete copy");
    FrameBufferPool sparse;
    std::shared_ptr<std::uint8_t> displayed;
    std::size_t sparseBytes = 0;
    for (unsigned i = 0; i < 300; ++i) {
        const unsigned x = i % 2 ? 15 : 0, y = i % 2 ? 31 : 0;
        source[y][4*x] = static_cast<std::uint8_t>(i);
        std::size_t bytes = 0;
        displayed = sparse.Snapshot(source[0], 16, 32, 68, {x, y, x+1, y+1}, &bytes);
        sparseBytes += bytes;
        for (unsigned r = 0; r < 32; ++r)
            Check(!std::memcmp(source[r], displayed.get() + r*64, 64), "distant damage matches source");
    }
    Check(sparseBytes == 2*2048 + 298*8, "distant updates avoid full-frame copies");
    Check(sparse.RetainedBytes() == 4096, "two active buffers");
    sparse.TrimIdle();
    Check(sparse.RetainedBytes() == 2048 && displayed.get()[0] == source[0][0],
          "background trim preserves displayed pixels");
    auto restored = sparse.Snapshot(source[0], 16, 32, 68, {2,2,3,3}, &resizedBytes);
    Check(restored && resizedBytes == 2048, "trimmed slot is fully initialized on reuse");
    FrameBufferPool pool;
    auto visible = pool.Acquire(64);
    *visible = 42;
    auto queued = pool.Acquire(64);
    auto next = pool.Acquire(64);
    Check(visible != queued && visible != next && queued != next, "in-flight frames stay separate");
    const auto spare = next.get();
    next.reset();
    for (int i = 0; i < 1000; ++i) {
        auto writable = pool.Acquire(64);
        Check(writable.get() == spare, "reuse released buffer");
        *writable = 0;
    }
    auto larger = pool.Acquire(128);
    larger.get()[127] = 1;
    Check(*visible == 42 && larger != visible, "resize preserves outstanding snapshots");

    const RECT window{0, 0, 1120, 760};
    for (int index = 0; index < 3; ++index) {
        const RECT button = WindowControlBounds(1120, index);
        Check(button.top == 34 - button.bottom, "title buttons have equal vertical padding");
        Check(button.right - button.left == 26, "title button dimensions remain consistent");
    }
    static_assert(TcpAckRttMs(0) == -1 && TcpAckRttMs(UINT32_MAX) == -1);
    static_assert(FileSendBufferTarget(65536, 262144, 2097152, 32, 100000, 500000) == 262144);
    static_assert(FileSendBufferTarget(65536, 1048576, 2097152, 32, 100000, 500000) == 524288);
    static_assert(FileSendBufferTarget(65536, 262144, 2097152, 32, 1000, 500000) == 0);
    static_assert(FileSendBufferTarget(65536, 262144, 65536, 1, 100000, 500000) == 0);
    static_assert(FileSendBufferTarget(262144, 65536, 2097152, 32, 100000, 500000) == 0);
    static_assert(FileSendBufferTarget(65536, UINT32_MAX, 2097152, 32, 100000, 500000) == 0);
    static_assert(FileSendBufferTarget(65536, 65536, 2097152, 2, 400000, 500000) == 262144);
    static_assert(DriveMiBpsX100(50331648, 10490) == 457);
    static_assert(DriveMiBpsX100(1048576, 1000) == 100);
    static_assert(DriveMiBpsX100(1048576, 0) == 0);
    static_assert(TcpAckRttMs(800) == 0 && TcpAckRttMs(1000) == 1);
    static_assert(TcpAckRttMs(60499) == 60 && TcpAckRttMs(120500) == 121);
    HoverRtt rtt;
    rtt.Observe(0);
    rtt.Observe(UINT32_MAX);
    Check(!rtt.count && !rtt.hasDelta, "missing RTT values are not zero samples");
    rtt.Observe(750);
    Check(rtt.MeanMs() == 0.75 && !rtt.hasDelta, "first RTT retains sub-ms precision");
    rtt.Observe(12250);
    Check(rtt.MeanMs() == 6.5 && rtt.hasDelta && rtt.deltaUs == 11500,
          "TCP average uses all valid samples before rounding");
    rtt.Observe(0);
    rtt.Observe(2000);
    Check(!rtt.hasDelta && rtt.count == 3 && rtt.MeanMs() == 5,
          "missing observation interrupts adjacent RTT comparison only");
    rtt.Observe(2000);
    Check(rtt.hasDelta && !rtt.deltaUs, "identical observations have a real zero delta");
    rtt = {};
    rtt.Observe(3000000000u);
    rtt.Observe(2000000000u);
    Check(rtt.MeanMs() == 2500000 && rtt.deltaUs == 1000000000u, "64-bit RTT sum and falling RTT");
    RdpNetworkRates sessionA, sessionB;
    auto rates = sessionA.Sample(100, 200, 1);
    Check(rates.upload == 0 && rates.download == 0, "initial sample excludes handshake traffic");
    rates = sessionA.Sample(1124, 2248, 0.5);
    Check(rates.upload == 2048 && rates.download == 4096, "rates use bytes and actual elapsed time");
    rates = sessionB.Sample(900000, 800000, 0.5);
    Check(rates.upload == 0 && rates.download == 0, "another session has independent counter history");
    rates = sessionA.Sample(1124, 2248, 1);
    Check(rates.upload == 0 && rates.download == 0, "idle connection immediately returns to zero");
    rates = sessionA.Sample(0, 0, 1);
    Check(rates.upload == 0 && rates.download == 0, "reset counters do not underflow");
    RECT viewport = DesktopViewport(window, 62, false);
    Check(viewport.left == 62 && viewport.top == 34 && viewport.right == 1117 && viewport.bottom == 757,
          "window reserves right and bottom resize strips");
    for (int sidebar : {62, 224, 150}) {
        viewport = DesktopViewport(RECT{0, 0, 3840, 2160}, sidebar, true);
        Check(viewport.left == 0 && viewport.top == 0 && viewport.right == 3840 && viewport.bottom == 2160,
              "fullscreen never changes for floating sidebar");
    }

    DirtyFrame frame;
    frame.width = 4; frame.height = 3; frame.stride = 16;
    auto pixels = std::shared_ptr<std::uint8_t>(new std::uint8_t[48], std::default_delete<std::uint8_t[]>());
    for (unsigned y = 0; y < 3; ++y) for (unsigned x = 0; x < 4; ++x) {
        auto* pixel = pixels.get() + y * 16 + x * 4;
        pixel[0] = 20; pixel[1] = static_cast<BYTE>(y * 70); pixel[2] = static_cast<BYTE>(x * 50); pixel[3] = 255;
    }
    frame.pixels = pixels;
    POINT point{};
    Check(DesktopPointer(POINT{2, 1}, frame, false, point) && point.x == 2 && point.y == 1,
          "pointer stays in source pixels");
    Check(!DesktopPointer(POINT{6, 4}, frame, false, point), "blank area does not send remote clicks");
    Check(DesktopPointer(POINT{-4, 12}, frame, true, point) && point.x == 0 && point.y == 2,
          "drag release outside image clamps to desktop edge");

    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = 8; info.bmiHeader.biHeight = -6;
    info.bmiHeader.biPlanes = 1; info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* output = nullptr;
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &output, nullptr, 0);
    Check(dc && bitmap, "create render target");
    HGDIOBJ old = SelectObject(dc, bitmap);
    PatBlt(dc, 0, 0, 8, 6, BLACKNESS);
    PaintDesktopFrame(dc, frame);
    Check(GetPixel(dc, 2, 1) == RGB(100, 70, 20), "enlarged viewport preserves original pixels");
    Check(GetPixel(dc, 4, 3) == RGB(0, 0, 0), "enlarged viewport does not stretch desktop");
    PatBlt(dc, 0, 0, 8, 6, BLACKNESS);
    IntersectClipRect(dc, 0, 0, 2, 2);
    PaintDesktopFrame(dc, frame);
    SelectClipRgn(dc, nullptr);
    Check(GetPixel(dc, 1, 1) == RGB(50, 70, 20), "small viewport crops without resampling");
    Check(GetPixel(dc, 2, 1) == RGB(0, 0, 0), "viewport clipping respects bounds");
    PatBlt(dc, 0, 0, 8, 6, BLACKNESS);
    frame.damage = {2, 2, 4, 3};
    RECT paintRect{};
    Check(DesktopDamage(frame, frame, 1, 1, paintRect) && paintRect.left == 1 && paintRect.top == 1 &&
          paintRect.right == 3 && paintRect.bottom == 2, "translate damage for pan");
    Check(!DesktopDamage({}, frame, 0, 0, paintRect), "first frame repaints everything");
    IntersectClipRect(dc, paintRect.left, paintRect.top, paintRect.right, paintRect.bottom);
    Check(PaintDesktopFrame(dc, frame, 1, 1), "paint panned partial region");
    SelectClipRgn(dc, nullptr);
    Check(GetPixel(dc, 1, 1) == RGB(100, 140, 20) && GetPixel(dc, 2, 1) == RGB(150, 140, 20),
          "partial blit preserves source row and column");
    Check(GetPixel(dc, 0, 1) == RGB(0, 0, 0) && GetPixel(dc, 1, 0) == RGB(0, 0, 0),
          "pixels outside damage stay untouched");
    // Repaint an expanding viewport from one immutable frame, with a
    // white sentinel in each newly exposed column.
    PatBlt(dc, 0, 0, 8, 6, WHITENESS);
    for (int right = 1; right <= 4; ++right) {
        IntersectClipRect(dc, 0, 0, right, 3);
        Check(PaintDesktopFrame(dc, frame), "resize paints retained frame");
        SelectClipRgn(dc, nullptr);
        for (int y = 0; y < 3; ++y)
            Check(GetPixel(dc, right - 1, y) == RGB((right-1)*50, y*70, 20), "no exposed white strip");
    }
    SelectObject(dc, old); DeleteObject(bitmap); DeleteDC(dc);
    std::puts("PASS: viewport geometry, fullscreen overlays, pixel rendering, pointer mapping and drag release");
}
