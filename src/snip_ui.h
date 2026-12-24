// SPDX-License-Identifier: GPL-3.0-only
#pragma once
#include "snip_draw.h"
#include "SnipWindows.h"
typedef enum { IDLE, SELECTING, MOVING, RESIZING, DRAWING, DRAG_MARK, BEND, ROUNDING } Drag;
typedef struct {
    HWND window, edit, prevForeground;
    HFONT font, editFont, valueFont;
    Image icons, tint;
    int dpi, separators[TOOL_COUNT];
    bool dark, picker;
    UINT cancelKey;
    ULONGLONG cancelTime;
    POINT sample;
    RECT lens;
    Image desktop, shade, canvas, mask, scroll, frame;
    RECT area, hoverArea, snapParent, monitor, initial, bar, remove, items[TOOL_COUNT];
    POINT origin, start, last;
    SnipWindows remote;
    Document doc;
    PenStyle pen;
    COLORREF colors[2], baseColor;
    RECT colorPanel, hueBar, svBox, quick[12];
    double hue, sat, value;
    int colorDrag, quickHover;
    unsigned nextGradient;
    uint32_t visible;
    int hover, edge, activeColor, cell, segmentCount, failRun;
    Stitch *stitch;
    HWND border, preview, scrollTip;
    Drag drag;
    bool hint, armed, modal, scrolling, dirty, scrollError, atLimit;
} Snip;

static inline bool gradient_available(const Snip *s)
{
    int tool = s->pen.tool;
    if (tool == MOVE_AREA && s->doc.selected >= 0)
        tool = s->doc.history[s->doc.selected].pen.tool;
    return tool != TEXT_TOOL && tool != BLUR_AREA && tool != SPOTLIGHT;
}

#ifdef __cplusplus
extern "C" {
#endif
void layout_bar(Snip *s);
void open_palette(Snip *s);
void paint_palette(Snip *s, HDC dc);
int palette_hit(const Snip *s, POINT p);
COLORREF palette_sample(Snip *s, POINT p, int hit);
void paint_bar(Snip *s, HDC dc);
void paint_picker(Snip *s, HDC dc);
void update_picker(Snip *s, POINT p);
#ifdef __cplusplus
}
#endif
