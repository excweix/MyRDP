#pragma once

#include "FrameScheduler.h"
#include <windows.h>
#include <algorithm>
#include <cmath>

namespace remote {

// 超椭圆连续圆角（类似 iOS / macOS 图标）：n 越大转折越平顺，曲率连续过渡到直边。
constexpr float kSquircleExponent = 3.0f;

// 超椭圆在 45° 处的内缩量比同半径圆弧小，放宽曲线作用范围让两者视觉圆角大小一致，
// 同时保留苹果式连续曲率过渡。
inline float SquircleCornerExtent(float visualRadius) {
    constexpr float kCircleDiagonalInset = 1.0f - 0.70710678f;
    const float squircleDiagonalInset = 1.0f - std::pow(0.5f, 1.0f / kSquircleExponent);
    return visualRadius * kCircleDiagonalInset / squircleDiagonalInset;
}

// 超椭圆轮廓在某一轴上的归一化坐标，供多边形近似与像素覆盖共用。
inline float SquircleAxis(float v) {
    return std::pow(std::max(0.0f, v), 2.0f / kSquircleExponent);
}

inline RECT WindowControlBounds(int right, int column) {
    constexpr int size = 26;
    constexpr int top = (34 - size) / 2;
    const int edge = right - 8 - column * (size + 3);
    return RECT{edge - size, top, edge, top + size};
}

inline constexpr int kResizeBorder = 6;
inline constexpr int kSessionEdge = 3;

inline RECT DesktopViewport(const RECT& client, int sidebarWidth, bool fullscreen) {
    return fullscreen ? RECT{0, 0, client.right, client.bottom}
                      : RECT{sidebarWidth, 34, std::max<LONG>(sidebarWidth, client.right - kSessionEdge),
                             std::max<LONG>(34, client.bottom - kSessionEdge)};
}

inline bool DesktopPointer(POINT point, const DirtyFrame& frame, bool captured, POINT& remotePoint) {
    if (!frame.pixels || !frame.width || !frame.height) return false;
    const LONG maxX = static_cast<LONG>(frame.width - 1);
    const LONG maxY = static_cast<LONG>(frame.height - 1);
    if (!captured && (point.x < 0 || point.y < 0 || point.x > maxX || point.y > maxY)) return false;
    remotePoint = POINT{std::clamp(point.x, 0L, maxX), std::clamp(point.y, 0L, maxY)};
    return true;
}

// The window manager unions invalidations until WM_PAINT. New geometry
// must also clear the margins left by the previous desktop.
inline bool DesktopDamage(const DirtyFrame& previous, const DirtyFrame& next,
                          int panX, int panY, RECT& rect) {
    const auto& d = next.damage;
    if (!previous.pixels || previous.width != next.width || previous.height != next.height ||
        d.left >= d.right || d.top >= d.bottom || d.right > next.width || d.bottom > next.height)
        return false;
    rect = {LONG(d.left) - panX, LONG(d.top) - panY, LONG(d.right) - panX, LONG(d.bottom) - panY};
    return true;
}

// Keep source and destination pixels identical; the DC clip defines the viewport.
// offsetX/offsetY 为画面内容平移量（抓手拖动时可见区域在远程画面上的左上角坐标）。
inline bool PaintDesktopFrame(HDC dc, const DirtyFrame& frame, int offsetX = 0, int offsetY = 0) {
    if (!frame.pixels || !frame.width || !frame.height || frame.stride != frame.width * 4) return false;
    RECT clip{}, visible{};
    const RECT desktop{-offsetX, -offsetY, LONG(frame.width) - offsetX, LONG(frame.height) - offsetY};
    if (GetClipBox(dc, &clip) == ERROR || !IntersectRect(&visible, &clip, &desktop)) return false;
    const auto rows = visible.bottom - visible.top;
    const auto first = static_cast<std::size_t>(visible.top + offsetY);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = static_cast<LONG>(frame.width);
    info.bmiHeader.biHeight = -rows;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    // Keep the original pitch but expose only the requested top-down rows.
    return SetDIBitsToDevice(dc, visible.left, visible.top, visible.right - visible.left, rows,
                             visible.left + offsetX, 0, 0, rows,
                             frame.pixels.get() + first * frame.stride, &info, DIB_RGB_COLORS) != 0;
}

} // namespace remote
