#pragma once
#include <windows.h>
#include <iterator>
#include "snip.h"
#include <string>

namespace remote::screenshot {
inline constexpr int HotkeyId = 0x534e;
inline constexpr UINT RegistrationFailed = WM_APP + 0x534;
inline bool enabled = false;
inline bool picker = true;
inline bool recording = false;
// Whether RegisterHotKey owns the shortcut; the remote frame triggers it itself when not.
inline bool registered = false;
inline UINT key = VK_F1, modifiers = 0;
UINT Modifiers();
bool Valid(UINT code, UINT mods);
std::wstring Caption();
void Record(HWND owner, bool start);
bool Assign(HWND owner, UINT code, UINT mods);
void Trigger();
struct Button {
    const wchar_t* label;
    const wchar_t* key;
    bool visible = true;
};
inline Button buttons[] = {
    {L"移动", L"tool.move"}, {L"矩形", L"tool.rect"}, {L"箭头", L"tool.arrow"}, {L"文字", L"tool.text"},
    {L"模糊", L"tool.blur"}, {L"聚光灯", L"tool.glow"}, {L"序号", L"tool.number"},
    {L"直线", L"tool.line"}, {L"椭圆", L"tool.ellipse"}, {L"手绘", L"tool.freehand"},
    {L"纯色 1", L"color.1"}, {L"纯色 2", L"color.2"}, {L"渐变", L"color.3"}, {L"填充", L"edit.fill"},
    {L"线型", L"edit.line"}, {L"撤销", L"edit.undo"}, {L"重做", L"edit.redo"}, {L"字体行", L"edit.text_row"},
    {L"长截图", L"output.longshot"}, {L"复制", L"file.copy"}, {L"另存为", L"file.save"},
};

struct Group { const wchar_t* label; int start, end; };
inline constexpr Group groups[] = {
    {L"工具", MOVE_AREA, COLOR_ONE}, {L"颜色", COLOR_ONE, FILL_TOOL}, {L"编辑", FILL_TOOL, LONG_SHOT},
    {L"输出", LONG_SHOT, COPY_TOOL}, {L"文件", COPY_TOOL, CANCEL_TOOL}
};

inline int VisibleCount(const Group& group) {
    int count = 0;
    for (int i = group.start; i < group.end; ++i) count += buttons[i].visible;
    return count;
}

inline void ToggleGroup(const Group& group) {
    const bool show = VisibleCount(group) < group.end - group.start;
    for (int i = group.start; i < group.end; ++i) buttons[i].visible = show;
}

inline std::wstring Hidden() {
    std::wstring keys;
    for (const auto& button : buttons) {
        if (!button.visible) {
            if (!keys.empty()) keys += L' ';
            keys += button.key;
        }
    }
    return keys;
}

inline void LoadHidden(const std::wstring& keys) {
    const auto list = L" " + keys + L" ";
    for (auto& button : buttons)
        button.visible = list.find(std::wstring(L" ") + button.key + L" ") == std::wstring::npos;
}

void Enable(HWND owner, bool on);
DWORD Launch(SnipRenderer render, HWND remote, RECT viewport);
}
