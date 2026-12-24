// SPDX-License-Identifier: GPL-3.0-only
// AirSnip 1.2.2 toolbar/{layout,place,draw}.rs and picker/{draw,magnifier}.rs.
// 2026-12-22: ported to MyRDP's native Win32 selection window.
#include "snip_ui.h"
#include <cstring>
#include <cmath>
#include <cwchar>
#include <algorithm>
using std::max;
using std::min;
static constexpr COLORREF INK = RGB(32, 32, 32), PANEL = RGB(248, 248, 248);
static const wchar_t *const g_names[TOOL_COUNT] = {
    L"移动", L"矩形",   L"箭头", L"文字", L"模糊", L"聚光灯",   L"序号",    L"直线", L"椭圆",
    L"手绘", L"纯色 1", L"纯色 2",   L"渐变", L"填充", L"线型", L"撤销",     L"重做",    L"字体", L"长截图",
    L"复制", L"另存为", L"关闭", L"粗体", L"斜体", L"减小字号", L"增大字号"};

static int limit(int value, int lo, int hi)
{
    return max(lo, min(value, hi));
}
static void panel(HDC dc, RECT r, COLORREF color, int radius)
{
    SetDCBrushColor(dc, color);
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(NULL_PEN));
    if (!radius) {
        FillRect(dc, &r, (HBRUSH)GetStockObject(DC_BRUSH));
        return;
    }
    RoundRect(dc, r.left, r.top, r.right + 1, r.bottom + 1, radius, radius);
}
static void label(HDC dc, RECT r, const wchar_t *text, COLORREF color)
{
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}
/* 工具栏尺寸按同一 DPI 取整，图标、热区与分隔线共享坐标。 */
static int px(const Snip *s, int value)
{
    return MulDiv(value, s->dpi, 96);
}

/* 对应设置中的五组，隐藏整组时不留空隙。 */
static int tool_group(int tool)
{
    if (tool < COLOR_ONE) {
        return 0;
    }
    if (tool < FILL_TOOL) {
        return 1;
    }
    if (tool < LONG_SHOT) {
        return 2;
    }
    if (tool < COPY_TOOL) {
        return 3;
    }
    return 4;
}

/* 主行优先贴选区右边，文字第二行独立对齐。 */
void layout_bar(Snip *s)
{
    RECT view = s->monitor;
    POINT mid{(s->area.left + s->area.right) / 2 + s->origin.x, (s->area.top + s->area.bottom) / 2 + s->origin.y};
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (GetMonitorInfoW(MonitorFromPoint(mid, MONITOR_DEFAULTTONEAREST), &mi)) {
        view = mi.rcWork;
        OffsetRect(&view, -s->origin.x, -s->origin.y);
    }
    if (s->scrolling) {
        GetClientRect(s->window, &view);
        memset(s->items,0,sizeof(s->items));
        memset(s->separators,0,sizeof(s->separators));
        s->bar = view;
        int size = px(s,28), x = view.right-px(s,6)-size;
        for (int id : {CANCEL_TOOL,COPY_TOOL,SAVE_AS,UNDO_TOOL}) {
            if (!(s->visible & (1u<<id))) continue;
            s->items[id] = {x,0,x+size,view.bottom};
            x -= size+px(s,4);
        }
        return;
    }
    const int pad = px(s, 5), gap = px(s, 4), sep = px(s, 9), full = px(s, 34);
    const int maxWidth = view.right - view.left - 2 * px(s, 4);
    int x = pad, y = 0, last = -1, width = 0;
    memset(s->items, 0, sizeof(s->items));
    memset(s->separators, 0, sizeof(s->separators));
    for (int i = 0; i <= CANCEL_TOOL; i++) {
        if (i == FONT_TOOL || !(s->visible & (1u << i))) {
            continue;
        }
        int group = tool_group(i);
        int size = s->cell;
        int w = i == STROKE ? size * 2 : size;
        int space = last < 0 ? 0 : group == last ? gap : sep;
        if (x + space + w + pad > maxWidth && last >= 0) {
            x = pad;
            y += full;
            space = 0;
        }
        if (space == sep) {
            s->separators[i] = x + space / 2;
        }
        x += space;
        int top = y + (full - size) / 2;
        s->items[i] = (RECT){x, top, x + w, top + size};
        x += w;
        last = group;
        width = max(width, x + pad);
    }
    int height = width ? y + full : 0;
    bool text =
        s->pen.tool == TEXT_TOOL || (s->doc.selected >= 0 && s->doc.history[s->doc.selected].pen.tool == TEXT_TOOL);
    if (!s->scrolling && text && (s->visible & (1u << FONT_TOOL))) {
        const int ids[] = {FONT_TOOL, BOLD_TOOL, ITALIC_TOOL, SMALLER_TOOL, LARGER_TOOL};
        x = pad;
        int top = height + (width ? px(s, 3) : 0) + (px(s, 30) - s->cell) / 2;
        for (int j = 0; j < 5; j++) {
            if (j == 1 || j == 3) {
                x += sep - gap;
                s->separators[ids[j]] = x - sep / 2;
            }
            int w = j == 0 ? px(s, 132) : s->cell;
            if (j == 4) {
                x += px(s, 34) + gap;
            }
            s->items[ids[j]] = (RECT){x, top, x + w, top + s->cell};
            x += w + gap;
        }
        width = max(width, x - gap + pad);
        height += height ? px(s, 33) : px(s, 30);
    }
    if (!width) {
        SetRectEmpty(&s->bar);
        return;
    }
    x = limit(s->area.left, view.left + px(s, 4), view.right - width - px(s, 4));
    y = s->area.bottom + px(s, 8);
    if (y + height + px(s, 8) > view.bottom) {
        y = s->area.top - height - px(s, 38);
    }
    if (y < view.top) {
        y = limit(view.bottom - height - px(s, 4), view.top, view.bottom - height);
    }
    s->bar = (RECT){x, y, x + width, y + height};
    for (int i = 0; i < TOOL_COUNT; i++) {
        if (!IsRectEmpty(&s->items[i])) {
            OffsetRect(&s->items[i], x, y);
        }
    }
}

/* SVG 蒙版只在打开时创建。以预乘透明度给图标着色，避免 GDI 字体基线差异。 */
static void paint_icon(Snip *s, HDC dc, int i, RECT r, COLORREF color)
{
    if (!s->icons.data || !s->tint.data) {
        static const wchar_t *const marks[] = {
            L"移", L"□", L"↗", L"T", L"糊", L"聚", L"①", L"╱", L"○",
            L"笔", L"1", L"2", L"渐", L"填", L"线", L"撤", L"重", L"字",
            L"长", L"复", L"存", L"×", L"B", L"I", L"−", L"+"};
        static_assert(sizeof(marks) / sizeof(*marks) == TOOL_COUNT);
        label(dc, r, marks[i], color);
        return;
    }
    int size = s->icons.height;
    int w = i == STROKE || i == FONT_TOOL ? px(s, 10) : i >= COLOR_ONE && i <= GRADIENT_TOOL ? px(s, 22) : size;
    int x = (r.left + r.right - w) / 2, y = (r.top + r.bottom - w) / 2;
    if (i == STROKE || i == FONT_TOOL) {
        x = r.right - w - px(s, 2);
    }
    GdiFlush();
    for (int row = 0; row < size; row++) {
        for (int col = 0; col < size; col++) {
            uint32_t a = s->icons.data[row * s->icons.width + i * size + col] >> 24;
            COLORREF c = color;
            s->tint.data[row * size + col] =
                (a << 24) | RGB(GetBValue(c) * a / 255, GetGValue(c) * a / 255, GetRValue(c) * a / 255);
        }
    }
    AlphaBlend(dc, x, y, w, w, s->tint.dc, 0, 0, size, size, BLENDFUNCTION{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA});
}

/* 线型按钮反映实际所选样式，右侧箭头的中心与笔画共线。 */
static void paint_stroke(const Snip *s, HDC dc, RECT r, COLORREF color)
{
    int length = s->pen.style == PS_SOLID ? r.right - r.left : px(s, 7);
    int y = (r.top + r.bottom - px(s, 2)) / 2;
    int end = r.right - px(s, 14);
    for (int x = r.left + px(s, 2); x < end;) {
        panel(dc, RECT{x, y, min(end, x + length), y + px(s, 2)}, color, 0);
        x += length + px(s, 3);
        if (s->pen.style == PS_DASHDOT && x < end) {
            panel(dc, RECT{x, y, min(end, x + px(s, 2)), y + px(s, 2)}, color, 0);
            x += px(s, 5);
        }
    }
}

static COLORREF blend(COLORREF a, COLORREF b, int amount)
{
    auto mix = [amount](int x, int y) { return (x*(255-amount)+y*amount+127)/255; };
    return RGB(mix(GetRValue(a),GetRValue(b)), mix(GetGValue(a),GetGValue(b)), mix(GetBValue(a),GetBValue(b)));
}

static void swatch(Snip *s, HDC dc, RECT r, COLORREF color, COLORREF surface, bool active, bool gradient)
{
    InflateRect(&r, -px(s, 2), -px(s, 2));
    if (active) {
        constexpr int alpha[] = {0,150,95,70,52,40,30,22};
        COLORREF layer = surface;
        for (int k = 7; k; --k) {
            RECT ring = r;
            int e = px(s,k);
            InflateRect(&ring, e, e);
            layer = blend(layer, color, alpha[k]);
            panel(dc, ring, layer, 2*(px(s,4)+e));
        }
    }
    panel(dc, r, blend(color, s->dark ? RGB(255,255,255) : 0, 38), px(s,5));
    InflateRect(&r,-1,-1);
    panel(dc, r, color, px(s,4));
    if (gradient && s->tint.data) {
        int size = s->tint.width;
        GdiFlush();
        for (int y=0; y<size; ++y) {
            for (int x=0; x<size; ++x) {
                double d = std::hypot(2*x+1-size, 2*y+1-size)/size;
                COLORREF c = blend(RGB(255,255,255), color, (int)(min(1.0,d/std::sqrt(2.0))*255));
                s->tint.data[y*size+x] = RGB(GetBValue(c),GetGValue(c),GetRValue(c));
            }
        }
        int saved = SaveDC(dc);
        HRGN clip = CreateRoundRectRgn(r.left,r.top,r.right+1,r.bottom+1,px(s,4),px(s,4));
        ExtSelectClipRgn(dc,clip,RGN_AND);
        StretchBlt(dc,r.left,r.top,r.right-r.left,r.bottom-r.top,s->tint.dc,0,0,size,size,SRCCOPY);
        RestoreDC(dc,saved);
        DeleteObject(clip);
    }
}

/* 每组以首个可见按钮为分隔线锚点，避免单项隐藏后残留竖线。 */
void paint_bar(Snip *s, HDC dc)
{
    layout_bar(s);
    if (IsRectEmpty(&s->bar)) {
        return;
    }
    RECT outline = s->bar;
    InflateRect(&outline, 1, 1);
    COLORREF surface = s->dark ? RGB(32, 32, 32) : RGB(248, 248, 248);
    COLORREF normal = s->dark ? RGB(238, 238, 238) : RGB(57, 57, 57);
    COLORREF dim = s->dark ? RGB(95, 95, 95) : RGB(200, 200, 200);
    COLORREF divider = s->dark ? RGB(68, 68, 68) : RGB(230, 230, 230);
    panel(dc, outline, s->dark ? RGB(84, 84, 84) : RGB(210, 210, 210), px(s, 8));
    panel(dc, s->bar, surface, px(s, 7));
    SelectObject(dc, s->font);
    for (int i = 0; i < TOOL_COUNT; i++) {
        RECT r = s->items[i];
        if (IsRectEmpty(&r)) {
            continue;
        }
        if (s->scrolling) InflateRect(&r,0,-(r.bottom-r.top-(r.right-r.left))/2);
        int cy = (r.top + r.bottom) / 2;
        if (s->separators[i]) {
            int x = s->bar.left + s->separators[i];
            panel(dc, RECT{x, cy - px(s, 10), x + 1, cy + px(s, 10)}, divider, 0);
        }
        bool active = !s->scrolling && (i == s->pen.tool || i == s->activeColor || (i == FILL_TOOL && s->pen.filled) ||
                                        (i == BOLD_TOOL && s->pen.font.lfWeight >= FW_BOLD) ||
                                        (i == ITALIC_TOOL && s->pen.font.lfItalic));
        bool off = (i == UNDO_TOOL && !(s->scrolling ? s->segmentCount : s->doc.count)) ||
                   (i == REDO_TOOL && s->doc.count >= s->doc.total);
        if (i == GRADIENT_TOOL && !gradient_available(s)) {
            swatch(s, dc, r, dim, surface, false, false);
            continue;
        }
        if (i >= COLOR_ONE && i <= GRADIENT_TOOL) {
            if (i == COLOR_ONE && !gradient_available(s) && s->activeColor == GRADIENT_TOOL) active = true;
            COLORREF c = i == GRADIENT_TOOL ? s->baseColor : s->colors[i-COLOR_ONE];
            if (i == GRADIENT_TOOL) {
                COLORREF palette[256];
                gradient_palette(c, s->nextGradient, palette);
                c = palette[0];
            }
            swatch(s, dc, r, c, surface, active, i == GRADIENT_TOOL);
            continue;
        }
        if (active || (i == s->hover && !off)) {
            COLORREF selected = blend(surface, RGB(26,115,232), s->dark ? 90 : 40);
            panel(dc, r, active ? selected : s->dark ? RGB(52, 52, 52) : RGB(239, 239, 239), px(s, 5));
        }
        COLORREF color = (off || (i <= PENCIL && !active)) ? dim : normal;
        if (active && i > PENCIL) color = RGB(26,115,232);
        if (i == STROKE) {
            paint_stroke(s, dc, r, color);
        }
        if (i == FONT_TOOL) {
            RECT name = {r.left + px(s, 6), r.top, r.right - px(s, 16), r.bottom};
            SetTextColor(dc, normal);
            SetBkMode(dc, TRANSPARENT);
            DrawTextW(dc, s->pen.font.lfFaceName, -1, &name,
                      DT_LEFT | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | DT_NOPREFIX);
            wchar_t size[12];
            swprintf(size, 12, L"%d", (int)abs(s->pen.font.lfHeight));
            RECT field = {s->items[SMALLER_TOOL].right, r.top, s->items[LARGER_TOOL].left, r.bottom};
            label(dc, field, size, normal);
        }
        paint_icon(s, dc, i, r, color);
    }
    SelectObject(dc, GetStockObject(DEFAULT_GUI_FONT));
    if (s->hint && s->hover >= 0 && !s->scrolling && !IsRectEmpty(&s->items[s->hover])) {
        RECT r = s->items[s->hover];
        int x = limit((r.left + r.right) / 2 - px(s, 40), s->monitor.left, s->monitor.right - px(s, 80));
        int y = s->bar.top > s->monitor.top + px(s, 32) ? s->bar.top - px(s, 31) : s->bar.bottom + px(s, 4);
        RECT tip = {x, y, x + px(s, 80), y + px(s, 26)};
        panel(dc, tip, INK, px(s, 6));
        label(dc, tip, g_names[s->hover], PANEL);
    }
}

// Mirror AirSnip's independent axis flip. The panel never covers the sampled pixel.
static int place_axis(int pos, int size, int offset, int lo, int hi)
{
    if (pos + offset + size <= hi) {
        return max(lo, pos + offset);
    }
    if (pos - offset - size >= lo) {
        return pos - offset - size;
    }
    return limit(pos + offset, lo, hi - size);
}
void update_picker(Snip *s, POINT p)
{
    if (!s->picker || s->scrolling) {
        return;
    }
    if (s->window && s->pen.tool == MOVE_AREA && !IsRectEmpty(&s->lens)) {
        InvalidateRect(s->window, &s->lens, FALSE);
    }
    s->sample = p;
    const int cell = px(s, 8), pad = px(s, 3), offset = px(s, 20), margin = px(s, 4);
    int w = 17 * cell + 2 * pad, h = 15 * cell + 2 * pad + px(s, 4) + px(s, 42);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    POINT global{p.x + s->origin.x, p.y + s->origin.y};
    GetMonitorInfoW(MonitorFromPoint(global, MONITOR_DEFAULTTONEAREST), &mi);
    RECT v = mi.rcMonitor;
    OffsetRect(&v, -s->origin.x, -s->origin.y);
    int x = place_axis(p.x, w, offset, v.left + margin, v.right - margin);
    int y = place_axis(p.y, h, offset, v.top + margin, v.bottom - margin);
    s->lens = {x, y, x + w, y + h};
    if (s->window && s->pen.tool == MOVE_AREA) {
        InvalidateRect(s->window, &s->lens, FALSE);
    }
}
void paint_picker(Snip *s, HDC dc)
{
    if (!s->picker || s->pen.tool != MOVE_AREA || s->drag != IDLE || s->edit || s->scrolling || IsRectEmpty(&s->lens)) {
        return;
    }
    POINT p = s->sample;
    auto &src = s->desktop;
    if (p.x < 0 || p.y < 0 || p.x >= src.width || p.y >= src.height) {
        return;
    }
    const int cell = px(s, 8), pad = px(s, 3);
    RECT info = s->lens, mag = info;
    mag.bottom = mag.top + 15 * cell + 2 * pad;
    info.top = mag.bottom + px(s, 4);
    COLORREF bg = s->dark ? INK : PANEL, fg = s->dark ? PANEL : INK;
    panel(dc, mag, bg, px(s, 6));
    int cols = (mag.right - mag.left - 2 * pad) / cell;
    int x0 = mag.left + pad, y0 = mag.top + pad;
    for (int row = 0; row < 15; row++) {
        int sy = p.y + row - 7;
        if (sy < 0 || sy >= src.height) {
            continue;
        }
        for (int col = 0; col < cols; col++) {
            int sx = p.x + col - cols / 2;
            if (sx < 0 || sx >= src.width) {
                continue;
            }
            auto c = src.data[sy * src.width + sx];
            int x = x0 + col * cell, y = y0 + row * cell;
            panel(dc, {x, y, x + cell, y + cell},
                  RGB(GetBValue(c) * 165 / 255, GetGValue(c) * 165 / 255, GetRValue(c) * 165 / 255), 0);
            panel(dc, {x + 1, y + 1, x + cell, y + cell}, RGB(GetBValue(c), GetGValue(c), GetRValue(c)), 0);
        }
    }
    int x = x0 + (cols / 2) * cell, y = y0 + 7 * cell;
    RECT center{x, y, x + cell, y + cell};
    SetDCBrushColor(dc, RGB(26, 115, 232));
    for (int i = 0; i < px(s, 2); i++) {
        FrameRect(dc, &center, (HBRUSH)GetStockObject(DC_BRUSH));
        InflateRect(&center, -1, -1);
    }
    panel(dc, info, bg, px(s, 6));
    auto color = src.data[p.y * src.width + p.x] & 0xffffffu;
    int left = info.left + px(s, 10), top = info.top + px(s, 10), side = px(s, 22);
    panel(dc, {left, top, left + side, top + side}, RGB(GetBValue(color), GetGValue(color), GetRValue(color)),
          px(s, 6));
    wchar_t value[10];
    swprintf(value, 10, L"#%06X", color);
    HGDIOBJ old = SelectObject(dc, s->valueFont);
    label(dc, {left + side + px(s, 7), info.top, info.right - px(s, 10), info.bottom}, value, fg);
    SelectObject(dc, old);
}

// AirSnip editor/palette.rs and overlay/toolbar/colorpanel.
static constexpr COLORREF quickColors[] = {
    RGB(255,255,255), RGB(0,0,0), RGB(158,158,158), RGB(229,57,53), RGB(251,140,0), RGB(253,216,53),
    RGB(67,160,71), RGB(0,172,193), RGB(30,136,229), RGB(142,36,170), RGB(216,27,96), RGB(109,76,65)
};

static COLORREF hsv(double hue, double sat, double val)
{
    auto channel = [&](double n) {
        double k = std::fmod(n+hue/60,6.);
        return (int)std::round(255*val*(1-sat*std::clamp(min(k,4-k),0.,1.)));
    };
    return RGB(channel(5),channel(3),channel(1));
}

static void set_hsv(Snip *s, COLORREF c)
{
    double r = GetRValue(c), g = GetGValue(c), b = GetBValue(c);
    double hi = max(r,max(g,b)), range = hi-min(r,min(g,b));
    s->value = hi/255;
    s->sat = hi ? range/hi : 0;
    s->hue = !range ? 0 : 60*(hi == r ? (g-b)/range : hi == g ? 2+(b-r)/range : 4+(r-g)/range);
    if (s->hue < 0) s->hue += 360;
}

void open_palette(Snip *s)
{
    RECT anchor = s->items[s->activeColor], v = s->monitor;
    int pad = px(s,8), side = px(s,24), w = px(s,208);
    int h = pad*5+px(s,14)+px(s,104)+side*2;
    int x = limit((anchor.left+anchor.right-w)/2,v.left+px(s,4),v.right-w-px(s,4));
    int y = s->bar.top-px(s,6)-h;
    if (y < v.top+px(s,4)) y = min((int)s->bar.bottom+px(s,6),(int)v.bottom-h-px(s,4));
    s->colorPanel = {x,y,x+w,y+h};
    s->hueBar = {x+pad,y+pad,x+w-pad,y+pad+px(s,14)};
    y = s->hueBar.bottom+pad;
    s->svBox = {x+pad,y,x+w-pad,y+px(s,104)};
    int x0 = x+(w-6*side-5*pad)/2;
    for (int i=0; i<12; ++i) {
        int left = x0+i%6*(side+pad), top = s->svBox.bottom+pad+i/6*(side+pad);
        s->quick[i] = {left,top,left+side,top+side};
    }
    s->hint = false;
    s->quickHover = -1;
    set_hsv(s,s->baseColor);
}

int palette_hit(const Snip *s, POINT p)
{
    if (!PtInRect(&s->colorPanel,p)) return -1;
    if (PtInRect(&s->hueBar,p)) return 1;
    if (PtInRect(&s->svBox,p)) return 2;
    for (int i=0;i<12;i++) if (PtInRect(&s->quick[i],p)) return i+3;
    return 0;
}

COLORREF palette_sample(Snip *s, POINT p, int hit)
{
    auto unit = [](int v,int lo,int hi) { return std::clamp(double(v-lo)/(hi-lo-1),0.,1.); };
    if (hit == 1) s->hue = 360*unit(p.x,s->hueBar.left,s->hueBar.right);
    else if (hit == 2) {
        s->sat = unit(p.x,s->svBox.left,s->svBox.right);
        s->value = 1-unit(p.y,s->svBox.top,s->svBox.bottom);
    } else if (hit >= 3 && hit < 15) set_hsv(s,quickColors[hit-3]);
    return hsv(s->hue,s->sat,s->value);
}

void paint_palette(Snip *s,HDC dc)
{
    if (IsRectEmpty(&s->colorPanel)) return;
    RECT frame = s->colorPanel;
    InflateRect(&frame,1,1);
    COLORREF border = s->dark ? RGB(84,84,84) : RGB(210,210,210);
    panel(dc,frame,border,px(s,12));
    panel(dc,s->colorPanel,s->dark ? RGB(32,32,32) : PANEL,px(s,12));
    for (RECT r : {s->hueBar,s->svBox}) {
        bool strip = r.top == s->hueBar.top;
        int w = r.right-r.left, h = r.bottom-r.top;
        Image pixels{};
        if (image_create(&pixels,w,h)) return;
        for (int x=0;x<w;x++) {
            double u = double(x)/(w-1);
            COLORREF c = hsv(strip ? u*360 : s->hue,strip ? 1 : u,1);
            for (int y=0;y<h;y++) {
                int t = strip ? 255 : 255-y*255/(h-1);
                pixels.data[y*w+x] = RGB(GetBValue(c)*t/255,GetGValue(c)*t/255,GetRValue(c)*t/255);
            }
        }
        BitBlt(dc,r.left,r.top,w,h,pixels.dc,0,0,SRCCOPY);
        image_free(&pixels);
    }
    int saved = SaveDC(dc);
    SelectObject(dc,GetStockObject(NULL_BRUSH));
    SelectObject(dc,GetStockObject(DC_PEN));
    for (RECT r : {s->hueBar,s->svBox}) {
        bool strip = r.top == s->hueBar.top;
        int x = r.left+(int)std::round((strip ? s->hue/360 : s->sat)*(r.right-r.left-1));
        int y = r.top+(int)std::round((strip ? .5 : 1-s->value)*(r.bottom-r.top-1));
        if (strip) {
            int width=px(s,3), inset=px(s,1);
            RECT marker={x-width/2,r.top+inset,x-width/2+width,r.bottom-inset};
            InflateRect(&marker,1,1);
            panel(dc,marker,RGB(60,60,60),px(s,3));
            InflateRect(&marker,-1,-1);
            panel(dc,marker,RGB(255,255,255),px(s,3));
            SelectObject(dc,GetStockObject(NULL_BRUSH));
            SelectObject(dc,GetStockObject(DC_PEN));
            continue;
        }
        for (int k=0;k<=px(s,2);k++) {
            int d = px(s,6)-k;
            SetDCPenColor(dc,k ? RGB(255,255,255) : RGB(25,25,25));
            Ellipse(dc,x-d,y-d,x+d+1,y+d+1);
        }
    }
    RestoreDC(dc,saved);
    for (int i=0;i<12;i++) {
        RECT r = s->quick[i];
        bool highlight = i == s->quickHover || quickColors[i] == s->baseColor;
        if (highlight) InflateRect(&r,1,1);
        panel(dc,r,highlight ? RGB(26,115,232) : border,px(s,8));
        r = s->quick[i];
        InflateRect(&r,-1,-1);
        panel(dc,r,quickColors[i],px(s,7));
    }
}
