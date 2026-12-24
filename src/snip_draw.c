/* 2026-12-22 Codex: 在独立蒙版上光栅化笔画，避免工具栏、手柄进入导出图。 */
#include "snip_draw.h"
#include <math.h>
#include <wchar.h>

/* 同一个对象只渲染光标之前的最后一个版本。 */
bool mark_current(const Document *doc, int index)
{
    const Mark *m = &doc->history[index];
    if (m->deleted || (doc->editing && m->id == doc->draft.id)) {
        return false;
    }
    for (int j = index + 1; j < doc->count; j++) {
        if (doc->history[j].id == m->id) {
            return false;
        }
    }
    return true;
}

/* AirSnip render/badge.rs: bold metrics shared by preview, export and hit testing. */
static HFONT badge_font(int size)
{
    return CreateFontW(-size,0,0,0,FW_BOLD,0,0,0,DEFAULT_CHARSET,0,0,ANTIALIASED_QUALITY,0,L"Segoe UI");
}

void measure_badge(Mark *m, HDC dc)
{
    int size = m->pen.numberSize ? m->pen.numberSize : 20;
    HFONT font = badge_font(size);
    HGDIOBJ old = SelectObject(dc,font);
    SIZE extent = {0};
    GetTextExtentPoint32W(dc,m->text,(int)wcslen(m->text),&extent);
    SelectObject(dc,old);
    DeleteObject(font);
    m->badgeRadius = (int)ceil(fmax(extent.cx*.5 + size*.35, size*.8));
}

static int badge_radius(const Mark *m)
{
    return m->badgeRadius ? m->badgeRadius : 16;
}

/* 无论拖动方向，返回有序的包围框。 */
RECT mark_bounds(const Mark *m)
{
    RECT r = {min(m->a.x, m->b.x), min(m->a.y, m->b.y), max(m->a.x, m->b.x), max(m->a.y, m->b.y)};
    for (int i = 0; i < m->points; i++) {
        r.left = min(r.left, m->path[i].x);
        r.right = max(r.right, m->path[i].x);
        r.top = min(r.top, m->path[i].y);
        r.bottom = max(r.bottom, m->path[i].y);
    }
    if (m->pen.tool == ARROW) {
        for (int i = 0; i < 2; i++) {
            r.left = min(r.left, m->curve[i].x);
            r.right = max(r.right, m->curve[i].x);
            r.top = min(r.top, m->curve[i].y);
            r.bottom = max(r.bottom, m->curve[i].y);
        }
    }
    if (m->pen.tool == NUMBER_MARK) {
        int radius = badge_radius(m);
        r.left = min(r.left,m->a.x-radius);
        r.top = min(r.top,m->a.y-radius);
        r.right = max(r.right,m->a.x+radius);
        r.bottom = max(r.bottom,m->a.y+radius);
    }
    return r;
}

/* 手绘点列和曲线控制点随标注一起移动。 */
void mark_move(Mark *m, int x, int y)
{
    m->a.x += x;
    m->a.y += y;
    m->b.x += x;
    m->b.y += y;
    for (int i = 0; i < 2; i++) {
        m->curve[i].x += x;
        m->curve[i].y += y;
    }
    for (int i = 0; i < m->points; i++) {
        m->path[i].x += x;
        m->path[i].y += y;
    }
}

/* 以末段切向量确定箭头方向。 */
static void draw_arrow(HDC dc, const Mark *m)
{
    POINT p[] = {m->a, m->curve[0], m->curve[1], m->b};
    PolyBezier(dc, p, 4);
    double angle = atan2(p[3].y - p[2].y, p[3].x - p[2].x);
    int size = 10 + 2 * m->pen.weight;
    for (int i = 0; i < 2; i++) {
        double a = angle + (i ? 0.45 : -0.45);
        p[i].x = p[3].x - (LONG)(size * cos(a));
        p[i].y = p[3].y - (LONG)(size * sin(a));
    }
    p[2] = p[3];
    SelectObject(dc, GetStockObject(WHITE_BRUSH));
    Polygon(dc, p, 3);
}

/* 白色代表笔画覆盖率；序号内部用黑字剔出字符位置。 */
static void draw_mask(HDC dc, const Mark *m)
{
    RECT r = mark_bounds(m);
    int tool = m->pen.tool;
    int saved = SaveDC(dc);
    if (!saved) {
        return;
    }
    LOGBRUSH brush = {BS_SOLID, RGB(255, 255, 255), 0};
    HPEN pen =
        ExtCreatePen(PS_GEOMETRIC | PS_ENDCAP_ROUND | PS_JOIN_ROUND | m->pen.style, m->pen.weight, &brush, 0, NULL);
    SelectObject(dc, pen ? pen : GetStockObject(WHITE_PEN));
    bool solid = m->pen.filled || tool == BLUR_AREA || tool == SPOTLIGHT || tool == NUMBER_MARK;
    SelectObject(dc, GetStockObject(solid ? WHITE_BRUSH : NULL_BRUSH));
    SetBkMode(dc, TRANSPARENT);
    HFONT font = NULL;
    switch (tool) {
        case ARROW:
            draw_arrow(dc, m);
            break;
        case LINE_TOOL:
            MoveToEx(dc, m->a.x, m->a.y, NULL);
            LineTo(dc, m->b.x, m->b.y);
            break;
        case PENCIL:
            if (m->points > 1) {
                Polyline(dc, m->path, m->points);
            } else {
                Ellipse(dc, m->a.x - 1, m->a.y - 1, m->a.x + 2, m->a.y + 2);
            }
            break;
        case OVAL:
            Ellipse(dc, r.left, r.top, r.right, r.bottom);
            break;
        case NUMBER_MARK: {
            int radius = badge_radius(m);
            if (hypot(m->b.x-m->a.x,m->b.y-m->a.y) >= radius+1)
                draw_arrow(dc,m);
            break;
        }
        case TEXT_TOOL:
            font = CreateFontIndirectW(&m->pen.font);
            if (font) {
                SelectObject(dc, font);
            }
            SetTextColor(dc, RGB(255, 255, 255));
            DrawTextW(dc, m->text, -1, &r, DT_NOPREFIX | DT_WORDBREAK);
            break;
        default:
            RoundRect(dc, r.left, r.top, r.right, r.bottom, m->pen.radius * 2, m->pen.radius * 2);
            break;
    }
    RestoreDC(dc, saved);
    if (font) {
        DeleteObject(font);
    }
    if (pen) {
        DeleteObject(pen);
    }
}

/* 分离水平和垂直滑动窗口，时间复杂度不随模糊半径增长。 */
static void blur_line(const uint32_t *src, uint32_t *dst, int length, int step, int radius)
{
    int red = 0, green = 0, blue = 0, n = 0;
    for (int x = -radius; x < length; x++) {
        if (x + radius < length) {
            uint32_t c = src[(x + radius) * step];
            red += GetRValue(c);
            green += GetGValue(c);
            blue += GetBValue(c);
            n++;
        }
        if (x > radius) {
            uint32_t c = src[(x - radius - 1) * step];
            red -= GetRValue(c);
            green -= GetGValue(c);
            blue -= GetBValue(c);
            n--;
        }
        if (x >= 0) {
            dst[x] = RGB(red / n, green / n, blue / n);
        }
    }
}

/* 仅在标注包围框内分配临时缓冲，内存不足时以纯色遮盖敏感区域。 */
static void blur_pixels(Image *canvas, const Image *mask, RECT r, int radius)
{
    int w = r.right - r.left, h = r.bottom - r.top;
    uint32_t *tmp = malloc((size_t)w * h * 4);
    uint32_t *out = malloc((size_t)h * 4);
    uint32_t *base = canvas->data + r.top * canvas->width + r.left;
    if (tmp && out) {
        for (int y = 0; y < h; y++) {
            blur_line(base + y * canvas->width, tmp + y * w, w, 1, radius);
        }
        for (int x = 0; x < w; x++) {
            blur_line(tmp + x, out, h, w, radius);
            for (int y = 0; y < h; y++) {
                int i = (y + r.top) * canvas->width + r.left + x;
                if (mask->data[i] & 255) {
                    canvas->data[i] = out[y];
                }
            }
        }
    } else {
        PatBlt(canvas->dc, r.left, r.top, w, h, BLACKNESS);
    }
    free(tmp);
    free(out);
}

/* AirSnip editor/gradient.rs: eight OKLCH stops, interpolated in OKLab. */
typedef struct { double l, a, b; } Lab;
typedef struct { double r, g, b; } Linear;

static double linearize(int c)
{
    double v = c / 255.0;
    return v <= 0.04045 ? v / 12.92 : pow((v + 0.055) / 1.055, 2.4);
}

static int encode_channel(double v)
{
    v = fmin(1, fmax(0, v));
    return (int)round(255 * (v <= 0.0031308 ? 12.92*v : 1.055*pow(v, 1/2.4)-0.055));
}

static Lab to_lab(COLORREF c)
{
    double r = linearize(GetRValue(c)), g = linearize(GetGValue(c)), b = linearize(GetBValue(c));
    double l = cbrt(.4122214708*r + .5363325363*g + .0514459929*b);
    double m = cbrt(.2119034982*r + .6806995451*g + .1073969566*b);
    double s = cbrt(.0883024619*r + .2817188376*g + .6299787005*b);
    return (Lab){.2104542553*l + .793617785*m - .0040720468*s,
                 1.9779984951*l - 2.428592205*m + .4505937099*s,
                 .0259040371*l + .7827717662*m - .808675766*s};
}

static Linear from_lab(Lab v)
{
    double l = v.l + .3963377774*v.a + .2158037573*v.b;
    double m = v.l - .1055613458*v.a - .0638541728*v.b;
    double s = v.l - .0894841775*v.a - 1.291485548*v.b;
    l *= l*l;
    m *= m*m;
    s *= s*s;
    return (Linear){4.0767416621*l - 3.3077115913*m + .2309699292*s,
                    -1.2684380046*l + 2.6097574011*m - .3413193965*s,
                    -.0041960863*l - .7034186147*m + 1.707614701*s};
}

void gradient_palette(COLORREF base, unsigned index, COLORREF palette[256])
{
    Lab start = to_lab(base), stops[8];
    const double tau = 6.283185307179586;
    for (int i = 0; i < 8; ++i) {
        double t = i / 7.0;
        if (hypot(start.a, start.b) < .02) {
            stops[i] = start;
            stops[i].l = fmin(1, fmax(0, start.l - .2*t + .05*sin(index*1.3)*(1-t)));
            continue;
        }
        double hue = atan2(start.b, start.a) + tau*(index/8.0 + (index%2 ? -t : t));
        double l = .8 + .08*fmax(0, sin(hue)), x = cos(hue), y = sin(hue);
        double lo = 0, hi = .5;
        for (int k = 0; k < 14; ++k) {
            double c = (lo+hi)/2;
            Linear rgb = from_lab((Lab){l, c*x, c*y});
            if (rgb.r < 0 || rgb.r > 1 || rgb.g < 0 || rgb.g > 1 || rgb.b < 0 || rgb.b > 1)
                hi = c;
            else
                lo = c;
        }
        stops[i] = (Lab){l, .92*lo*x, .92*lo*y};
    }
    for (int i = 0; i < 256; ++i) {
        int j = min(6, i*7/255);
        double t = i*7/255.0-j;
        Lab a = stops[j], b = stops[j+1];
        Linear c = from_lab((Lab){a.l+(b.l-a.l)*t, a.a+(b.a-a.a)*t, a.b+(b.b-a.b)*t});
        palette[i] = RGB(encode_channel(c.r), encode_channel(c.g), encode_channel(c.b));
    }
}

/* Map the mask to the shape itself, independent of stroke padding and clipping. */
static int gradient_position(const Mark *m, RECT bounds, int x, int y)
{
    double w = max(1, bounds.right-bounds.left), h = max(1, bounds.bottom-bounds.top);
    double u = x-bounds.left, v = y-bounds.top, t;
    if (m->pen.tool == BOX && !m->pen.filled) {
        if (fmin(u,w-u) < fmin(v,h-v))
            t = u < w/2 ? 2*(w+h)-v : w+v;
        else
            t = v < h/2 ? u : 2*w+h-u;
        t /= 2*(w+h);
    } else if (m->pen.tool == OVAL && !m->pen.filled) {
        t = atan2(v/h-.5, u/w-.5)/6.283185307179586 + .5;
    } else if (m->pen.tool == LINE_TOOL || m->pen.tool == ARROW) {
        double dx = m->b.x-m->a.x, dy = m->b.y-m->a.y;
        t = ((x-m->a.x)*dx+(y-m->a.y)*dy)/fmax(1,dx*dx+dy*dy);
    } else {
        t = (u/w+v/h)*.5;
    }
    return (int)round(255*fmax(0,fmin(1,t)));
}

/* Encode cumulative distance in red, preserving blue for mask coverage. */
static void pencil_distance(HDC dc, const Mark *m)
{
    double distance[MAX_POINTS] = {0};
    for (int i = 1; i < m->points; ++i)
        distance[i] = distance[i-1] + hypot(m->path[i].x-m->path[i-1].x, m->path[i].y-m->path[i-1].y);
    double total = fmax(1, distance[m->points-1]);
    for (int i = 1; i < m->points; ++i) {
        POINT a = m->path[i-1], b = m->path[i];
        int steps = 1 + (int)((distance[i]-distance[i-1])*255/total);
        MoveToEx(dc, a.x, a.y, NULL);
        for (int k = 1; k <= steps; ++k) {
            double t = (double)k/steps;
            int value = (int)(255*(distance[i-1]+t*(distance[i]-distance[i-1]))/total);
            HPEN pen = CreatePen(PS_SOLID, m->pen.weight, RGB(value,255,255));
            HGDIOBJ old = SelectObject(dc, pen);
            LineTo(dc, a.x+MulDiv(b.x-a.x,k,steps), a.y+MulDiv(b.y-a.y,k,steps));
            SelectObject(dc, old);
            DeleteObject(pen);
        }
    }
}

/* COLORREF 转为 DIB 像素。 */
static uint32_t ink_color(COLORREF c)
{
    return RGB(GetBValue(c), GetGValue(c), GetRValue(c));
}

/* 按通道插值，避免相邻通道进位。 */
static uint32_t mix_color(uint32_t a, uint32_t b, int t)
{
    return RGB((GetRValue(a) * (255 - t) + GetRValue(b) * t) / 255, (GetGValue(a) * (255 - t) + GetGValue(b) * t) / 255,
               (GetBValue(a) * (255 - t) + GetBValue(b) * t) / 255);
}

/* 逐像素混合，不修改原始冻结画面。 */
static void paint_mark(Image *canvas, Image *mask, const Mark *m)
{
    RECT area = {0, 0, canvas->width, canvas->height}, r = mark_bounds(m);
    InflateRect(&r, 15 + 3 * m->pen.weight, 15 + 3 * m->pen.weight);
    if (!IntersectRect(&r, &r, &area)) {
        return;
    }
    PatBlt(mask->dc, r.left, r.top, r.right - r.left, r.bottom - r.top, BLACKNESS);
    bool pencil = m->pen.gradient && m->pen.tool == PENCIL && m->points > 1 && !m->pen.style;
    if (pencil) pencil_distance(mask->dc, m);
    else draw_mask(mask->dc, m);
    GdiFlush();
    if (m->pen.tool == BLUR_AREA) {
        blur_pixels(canvas, mask, r, m->pen.weight * 3);
        return;
    }
    uint32_t color = ink_color(m->pen.color);
    COLORREF palette[256];
    RECT bounds = mark_bounds(m);
    int radius = m->pen.tool == NUMBER_MARK ? badge_radius(m) : 0;
    if (radius) bounds = (RECT){m->a.x-radius,m->a.y-radius,m->a.x+radius,m->a.y+radius};
    if (m->pen.gradient) gradient_palette(m->pen.color, m->pen.gradientIndex, palette);
    for (int y = r.top; y < r.bottom; y++) {
        for (int x = r.left; x < r.right; x++) {
            int i = y * canvas->width + x;
            int alpha = mask->data[i] & 255;
            if (radius && abs(x-m->a.x)<=radius && abs(y-m->a.y)<=radius) {
                double coverage = radius+.5-hypot(x+.5-m->a.x,y+.5-m->a.y);
                int face = (int)round(255*fmin(1,fmax(0,coverage)));
                alpha = max(alpha,face);
            }
            if (!alpha) {
                continue;
            }
            uint32_t c = color;
            if (m->pen.gradient) {
                int t = pencil ? (int)((mask->data[i] >> 16) & 255) : gradient_position(m, bounds, x, y);
                c = ink_color(palette[t]);
            }
            uint32_t old = canvas->data[i];
            canvas->data[i] = mix_color(old, c, alpha);
        }
    }
    if (m->pen.tool == NUMBER_MARK) {
        int size = m->pen.numberSize ? m->pen.numberSize : 20;
        int saved = SaveDC(canvas->dc);
        HFONT font = badge_font(size);
        SelectObject(canvas->dc,font);
        /* GDI includes the descender in the line box. Center the digit ink instead. */
        TEXTMETRICW tm = {0};
        GetTextMetricsW(canvas->dc,&tm);
        MAT2 matrix = {{0,1},{0,0},{0,0},{0,1}};
        GLYPHMETRICS glyph = {0};
        int dy = 0;
        if (GetGlyphOutlineW(canvas->dc,L'0',GGO_METRICS,&glyph,0,NULL,&matrix) != GDI_ERROR)
            dy = tm.tmHeight/2-tm.tmAscent+glyph.gmptGlyphOrigin.y-(int)glyph.gmBlackBoxY/2;
        RECT badge = {m->a.x-radius,m->a.y-radius+dy,m->a.x+radius,m->a.y+radius+dy};
        COLORREF base = m->pen.gradient ? palette[0] : m->pen.color;
        int lum = GetRValue(base)*299 + GetGValue(base)*587 + GetBValue(base)*114;
        SetBkMode(canvas->dc,TRANSPARENT);
        SetTextColor(canvas->dc,lum >= 150000 ? RGB(0,0,0) : RGB(255,255,255));
        DrawTextW(canvas->dc,m->text,-1,&badge,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_NOPREFIX);
        RestoreDC(canvas->dc,saved);
        DeleteObject(font);
    }
}

/* 所有聚光区域先求并集，再绘制其余对象。 */
void draw_marks(const Document *doc, Image *canvas, Image *mask)
{
    bool dim = false;
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < doc->count + (int)doc->editing; i++) {
            if (i < doc->count && !mark_current(doc, i)) {
                continue;
            }
            const Mark *m = i == doc->count ? &doc->draft : &doc->history[i];
            if (m->pen.tool == SPOTLIGHT) {
                if (!pass) {
                    if (!dim) {
                        PatBlt(mask->dc, 0, 0, mask->width, mask->height, BLACKNESS);
                        dim = true;
                    }
                    draw_mask(mask->dc, m);
                }
            } else if (pass) {
                paint_mark(canvas, mask, m);
            }
        }
        if (!pass && dim) {
            GdiFlush();
            for (int i = 0; i < canvas->width * canvas->height; i++) {
                if (!(mask->data[i] & 255)) {
                    canvas->data[i] = (canvas->data[i] & 0xfefefe) >> 1;
                }
            }
        }
    }
}
