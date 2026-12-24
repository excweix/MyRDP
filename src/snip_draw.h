/* 2026-12-22 Codex: 以选区左上角为原点保存标注，撤销不保留整屏副本。 */
#ifndef MYRDP_SNIP_DRAW_H
#define MYRDP_SNIP_DRAW_H
#include "snip.h"
#include "snip_image.h"
#include <stdbool.h>
#define MAX_MARKS 192
#define MAX_POINTS 2048
typedef struct {
    int tool, weight, style, radius, numberSize;
    bool filled, gradient;
    COLORREF color;
    unsigned gradientIndex;
    LOGFONTW font;
} PenStyle;
#ifdef __cplusplus
extern "C" {
#endif
void gradient_palette(COLORREF base, unsigned index, COLORREF palette[256]);
#ifdef __cplusplus
}
#endif

typedef struct {
    PenStyle pen;
    int id, points, badgeRadius;
    POINT a, b, curve[2], path[MAX_POINTS];
    wchar_t text[1024];
    bool deleted;
} Mark;
typedef struct {
    Mark history[MAX_MARKS], draft;
    int count, total, selected;
    bool editing;
} Document;

/* 版本按对象 id 覆盖，撤销、重做只需移动当前版本游标。 */
bool mark_current(const Document *doc, int index);
void measure_badge(Mark *mark, HDC dc);
RECT mark_bounds(const Mark *mark);
void mark_move(Mark *mark, int x, int y);
/* 在预填底图的画布上绘制，mask 是相同尺寸的临时位图。 */
void draw_marks(const Document *doc, Image *canvas, Image *mask);
#endif
