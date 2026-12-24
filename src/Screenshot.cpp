#include "Screenshot.h"
#include "snip.h"

namespace remote::screenshot {
static HWND ownerWindow = nullptr;

UINT Modifiers() {
    return ((GetAsyncKeyState(VK_CONTROL) & 0x8000) ? MOD_CONTROL : 0) |
           ((GetAsyncKeyState(VK_MENU) & 0x8000) ? MOD_ALT : 0) |
           ((GetAsyncKeyState(VK_SHIFT) & 0x8000) ? MOD_SHIFT : 0) |
           (((GetAsyncKeyState(VK_LWIN) | GetAsyncKeyState(VK_RWIN)) & 0x8000) ? MOD_WIN : 0);
}

bool Valid(UINT code, UINT mods) {
    if (mods > 15) return false;
    return (code >= VK_F1 && code <= VK_F24) || code == VK_SNAPSHOT ||
           (mods && ((code >= 'A' && code <= 'Z') || (code >= '0' && code <= '9') ||
                     code == VK_SPACE || (code >= VK_NUMPAD0 && code <= VK_DIVIDE)));
}

std::wstring Caption() {
    if (recording) return L"请按下快捷键…";
    std::wstring text;
    if (modifiers & MOD_CONTROL) text += L"Ctrl + ";
    if (modifiers & MOD_ALT) text += L"Alt + ";
    if (modifiers & MOD_SHIFT) text += L"Shift + ";
    if (modifiers & MOD_WIN) text += L"Win + ";
    if (key == VK_SNAPSHOT) return text + L"PrtSc";
    if (key >= VK_F1 && key <= VK_F24) return text + L"F" + std::to_wstring(key - VK_F1 + 1);
    wchar_t name[64]{};
    GetKeyNameTextW(MapVirtualKeyW(key, MAPVK_VK_TO_VSC) << 16, name, 64);
    return text + name;
}

void Record(HWND owner, bool start) {
    if (start == recording) return;
    recording = start;
    if (registered) UnregisterHotKey(owner, HotkeyId);
    registered = false;
    if (!start && enabled) Enable(owner, true);
}

void Enable(HWND owner, bool on) {
    ownerWindow = owner;
    if (registered) UnregisterHotKey(owner, HotkeyId);
    registered = on && RegisterHotKey(owner, HotkeyId, modifiers | MOD_NOREPEAT, key);
    enabled = on; // Preserve the preference if another process owns the shortcut at startup.
    if (on && !registered)
        PostMessageW(owner, RegistrationFailed, 0, 0);
}

bool Assign(HWND owner, UINT code, UINT mods) {
    if (!recording || !Valid(code, mods)) return false;
    recording = false;
    if (!RegisterHotKey(owner, HotkeyId, mods | MOD_NOREPEAT, code)) {
        if (enabled) Enable(owner, true);
        return false;
    }
    key = code;
    modifiers = mods;
    registered = enabled;
    if (!enabled) UnregisterHotKey(owner, HotkeyId);
    return true;
}

void Trigger() {
    // 远程画面自己识别到快捷键时走这里，不依赖 RegisterHotKey 是否注册成功。
    if (ownerWindow && enabled) PostMessageW(ownerWindow, WM_HOTKEY, HotkeyId, MAKELPARAM(modifiers, key));
}

DWORD Launch(SnipRenderer render, HWND remote, RECT viewport) {
    static_assert(std::size(buttons) == CANCEL_TOOL);
    uint32_t visible = 0;
    for (size_t i = 0; i < std::size(buttons); ++i)
        if (buttons[i].visible) visible |= 1u << i;
    return snip_start(visible, picker, render, remote, viewport, snip_capture_desktop);
}
}
