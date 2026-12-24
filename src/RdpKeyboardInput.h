#pragma once
#include <windows.h>

namespace remote {

constexpr bool IsLockKey(WPARAM key) {
    return key == VK_CAPITAL || key == VK_NUMLOCK || key == VK_SCROLL;
}

constexpr bool FirstLockPress(UINT message, LPARAM keyData) {
    return (message == WM_KEYDOWN || message == WM_SYSKEYDOWN) && !(keyData & (1LL << 30));
}

// GetKeyState's low bit is the toggle state. The high bit only indicates a held key.
template<class ReadKey, class Send>
void ReadKeyboardLocks(ReadKey read, Send send) {
    auto toggled = [&](int key) { return (read(key) & 1) != 0; };
    send(toggled(VK_CAPITAL), toggled(VK_NUMLOCK), toggled(VK_SCROLL), toggled(VK_KANA));
}

} // namespace remote
