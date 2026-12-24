#pragma once

#include <windows.h>
#include <algorithm>

namespace remote {

constexpr UINT16 kPtrFlagsMove = 0x0800;
constexpr UINT16 kPtrFlagsDown = 0x8000;

struct MouseButtonMapping {
    UINT down, up, doubleClick;
    WORD xButton;
    UINT mask;
    UINT16 flags;
};

// X buttons use the separate RDP extended pointer event, with its own flag space.
inline constexpr MouseButtonMapping kMouseButtons[] = {
    {WM_LBUTTONDOWN, WM_LBUTTONUP, WM_LBUTTONDBLCLK, 0, MK_LBUTTON, 0x1000},
    {WM_RBUTTONDOWN, WM_RBUTTONUP, WM_RBUTTONDBLCLK, 0, MK_RBUTTON, 0x2000},
    {WM_MBUTTONDOWN, WM_MBUTTONUP, WM_MBUTTONDBLCLK, 0, MK_MBUTTON, 0x4000},
    {WM_XBUTTONDOWN, WM_XBUTTONUP, WM_XBUTTONDBLCLK, XBUTTON1, MK_XBUTTON1, 0x0001},
    {WM_XBUTTONDOWN, WM_XBUTTONUP, WM_XBUTTONDBLCLK, XBUTTON2, MK_XBUTTON2, 0x0002},
};

inline const MouseButtonMapping* MouseButtonFor(UINT message, WPARAM param) {
    for (const auto& button : kMouseButtons) {
        if (message != button.down && message != button.up && message != button.doubleClick) continue;
        if (!button.xButton || button.xButton == GET_XBUTTON_WPARAM(param)) return &button;
    }
    return nullptr;
}

template<class Send>
void SendWheelSteps(bool horizontal, int delta, Send send) {
    // RDP encodes a signed 9-bit two's complement rotation. Preserve partial detents.
    const UINT16 axis = horizontal ? 0x0400 : 0x0200;
    while (delta) {
        const int step = std::clamp(delta, -2 * WHEEL_DELTA, 2 * WHEEL_DELTA);
        send(static_cast<UINT16>(axis | (step & 0x01ff)));
        delta -= step;
    }
}

} // namespace remote
