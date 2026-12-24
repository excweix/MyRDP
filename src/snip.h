/* 2026-12-22 Codex: MyRDP 原生截图。所有调用都在已初始化 OLE 的窗口线程执行。 */
#ifndef MYRDP_SNIP_H
#define MYRDP_SNIP_H
#include <windows.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
typedef enum {
    MOVE_AREA,
    BOX,
    ARROW,
    TEXT_TOOL,
    BLUR_AREA,
    SPOTLIGHT,
    NUMBER_MARK,
    LINE_TOOL,
    OVAL,
    PENCIL,
    COLOR_ONE,
    COLOR_TWO,
    GRADIENT_TOOL,
    FILL_TOOL,
    STROKE,
    UNDO_TOOL,
    REDO_TOOL,
    FONT_TOOL,
    LONG_SHOT,
    COPY_TOOL,
    SAVE_AS,
    CANCEL_TOOL,
    BOLD_TOOL,
    ITALIC_TOOL,
    SMALLER_TOOL,
    LARGER_TOOL,
    TOOL_COUNT
} SnipTool;

/* 启动非模态截图，重复调用忽略。visible 的各位与 SnipTool 一一对应。 */
typedef BOOL (*SnipRenderer)(uint32_t *pixels, int size);
typedef BOOL (*SnipCapture)(HDC target, POINT origin, int w, int h);
BOOL snip_capture_desktop(HDC target, POINT origin, int w, int h);
DWORD snip_start(uint32_t visible, BOOL picker, SnipRenderer render, HWND remote, RECT viewport, SnipCapture capture);
/* 关闭当前选区并释放图像，允许重复调用。 */
void snip_close(void);
BOOL snip_active(void);
BOOL snip_scroll_key(UINT key, UINT modifiers, BOOL down);
COLORREF snip_color(unsigned index);
void snip_load_color(unsigned index, COLORREF color);
BOOL snip_colors_changed(void);
#ifdef __cplusplus
}
#endif
#endif
