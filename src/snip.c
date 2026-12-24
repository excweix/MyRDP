/* 2026-12-22 Codex: MyRDP 原生截图窗口，全部状态归界面线程所有。 */
#include "snip_draw.h"
#include <windowsx.h>
#include <commdlg.h>
#include <shlobj.h>
#include <commctrl.h>
#include <wchar.h>
#include <math.h>
#include <uxtheme.h>

#define ACCENT RGB(31, 112, 242)
#define PANEL RGB(250, 252, 255)
#define INK RGB(37, 48, 68)
#define TIMER_SCROLL 1
#define TIMER_HINT 2
#define TIMER_CANCEL 3

#include "snip_ui.h"
static Snip *g_snip;
static COLORREF swatches[2] = {RGB(229,57,53),RGB(251,140,0)};

static bool colorsChanged;
COLORREF snip_color(unsigned index) { return index < 2 ? swatches[index] : 0; }
void snip_load_color(unsigned index, COLORREF color)
{
    if (index < 2 && color <= 0xffffff) swatches[index]=color;
}
BOOL snip_colors_changed(void)
{
    if (g_snip || !colorsChanged) return FALSE;
    colorsChanged=false;
    return TRUE;
}

BOOL snip_active(void)
{
    return g_snip != NULL;
}
/* 将拖动位置限制在当前可用坐标内。 */
static int limit(int v, int low, int high)
{
    return max(low, min(high, v));
}

/* 桌面物理坐标与窗口客户区之间只转换一次，兼容左侧副屏。 */
static RECT monitor_at(const Snip *s, POINT p)
{
    p.x += s->origin.x;
    p.y += s->origin.y;
    MONITORINFO info = {0};
    info.cbSize = sizeof(info);
    GetMonitorInfoW(MonitorFromPoint(p, MONITOR_DEFAULTTONEAREST), &info);
    OffsetRect(&info.rcMonitor, -s->origin.x, -s->origin.y);
    return info.rcMonitor;
}

/* 获取可见窗口，跳过覆盖层和透明辅助窗。 */
static RECT snap_at(const Snip *s, POINT p, bool *remote)
{
    POINT screen = {p.x + s->origin.x, p.y + s->origin.y};
    RECT bounds = {0, 0, s->desktop.width, s->desktop.height};
    for (HWND w = GetTopWindow(NULL); w; w = GetWindow(w, GW_HWNDNEXT)) {
        RECT r;
        if (w == s->window || !IsWindowVisible(w) || IsIconic(w) ||
            (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TRANSPARENT)) {
            continue;
        }
        if (GetWindowRect(w, &r) && PtInRect(&r, screen)) {
            if (w == s->remote.root && PtInRect(&s->remote.viewport, p)) {
                if (remote) *remote = true;
                if (!snip_window_at(&s->remote, p, NULL, 0, &r)) return s->remote.viewport;
                return r;
            }
            OffsetRect(&r, -s->origin.x, -s->origin.y);
            if (IntersectRect(&r, &r, &bounds)) {
                return r;
            }
        }
    }
    return monitor_at(s, p);
}

static RECT snap_window(const Snip *s, POINT p)
{
    return snap_at(s, p, NULL);
}

/* 从冻结底图重建无界面元素的输出，鼠标仅悬停时复用上次合成。 */
static DWORD compose(Snip *s)
{
    int w = s->area.right - s->area.left, h = s->area.bottom - s->area.top;
    if (!s->dirty && s->canvas.data) {
        return ERROR_SUCCESS;
    }
    if (w != s->canvas.width || h != s->canvas.height || !s->mask.data) {
        image_free(&s->canvas);
        image_free(&s->mask);
        if (image_create(&s->canvas, w, h) || image_create(&s->mask, w, h)) {
            return ERROR_NOT_ENOUGH_MEMORY;
        }
    }
    if (!BitBlt(s->canvas.dc, 0, 0, w, h, s->desktop.dc, s->area.left, s->area.top, SRCCOPY)) {
        return ERROR_READ_FAULT;
    }
    draw_marks(&s->doc, &s->canvas, &s->mask);
    s->dirty = false;
    return ERROR_SUCCESS;
}

/* 热区与绘制共用布局，隐藏按钮不参与命中。 */
static int hit_button(const Snip *s, POINT p)
{
    if (!s->scrolling && (s->drag != IDLE || IsRectEmpty(&s->area))) {
        return -1;
    }
    for (int i = 0; i < TOOL_COUNT; i++) {
        if (PtInRect(&s->items[i], p)) {
            return i;
        }
    }
    return -1;
}

/* 所有 GDI 绘制状态仅在当前 WM_PAINT 中使用。 */
static void panel(HDC dc, RECT r, COLORREF color, int radius)
{
    SetDCBrushColor(dc, color);
    SelectObject(dc, GetStockObject(DC_BRUSH));
    SelectObject(dc, GetStockObject(NULL_PEN));
    RoundRect(dc, r.left, r.top, r.right + 1, r.bottom + 1, radius, radius);
}

/* 居中绘制工具图标或说明文字。 */
static void label(HDC dc, RECT r, const wchar_t *text, COLORREF color)
{
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, text, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
}

/* 绘制八个调整手柄以及选中对象的编辑边界。 */
static void paint_handles(Snip *s, HDC dc, RECT r)
{
    HBRUSH blue = CreateSolidBrush(ACCENT);
    if (!blue) {
        return;
    }
    FrameRect(dc, &r, blue);
    if (!IsRectEmpty(&s->area) && s->drag == IDLE) {
        for (int i = 0; i < 9; i++) {
            if (i == 4) {
                continue;
            }
            int x = r.left + (i % 3) * (r.right - r.left) / 2, y = r.top + (i / 3) * (r.bottom - r.top) / 2;
            RECT h = {x - 4, y - 4, x + 4, y + 4};
            FillRect(dc, &h, blue);
            InflateRect(&h, -1, -1);
            FillRect(dc, &h, GetStockObject(WHITE_BRUSH));
        }
        if (s->doc.selected >= 0) {
            Mark *m = &s->doc.history[s->doc.selected];
            RECT box = mark_bounds(m);
            InflateRect(&box, 3, 3);
            OffsetRect(&box, r.left, r.top);
            DrawFocusRect(dc, &box);
            int left = limit(box.right - 8, r.left, r.right - 18);
            int top = limit(box.top - 18, r.top, r.bottom - 18);
            s->remove = (RECT){left, top, left + 18, top + 18};
            panel(dc, s->remove, RGB(208, 62, 62), 16);
            label(dc, s->remove, L"×", PANEL);
            if (m->pen.tool == ARROW) {
                for (int j = 0; j < 2; j++) {
                    int x = r.left + m->curve[j].x, y = r.top + m->curve[j].y;
                    panel(dc, (RECT){x - 5, y - 5, x + 5, y + 5}, ACCENT, 10);
                }
            } else if (m->pen.tool == BOX || m->pen.tool == BLUR_AREA || m->pen.tool == SPOTLIGHT) {
                int x = box.left + 12 + m->pen.radius, y = box.top + 12;
                panel(dc, (RECT){x - 4, y - 4, x + 4, y + 4}, ACCENT, 8);
            }
        }
    }
    DeleteObject(blue);
}

/* 将工具栏最后绘制，避免进入复制和保存路径。 */
static void paint_window(Snip *s, HDC dc)
{
    if (s->scrolling) {
        RECT view;
        GetClientRect(s->window, &view);
        panel(dc, view, s->dark ? INK : PANEL, 0);
        SelectObject(dc, s->font);
        layout_bar(s);
        paint_bar(s, dc);
        SelectObject(dc,s->font);
        const wchar_t *status = s->atLimit ? L"已完成" :
            s->scrollError ? (stitch_transparent(s->stitch) ? L"抓不到画面 · 窗口半透明时请调到 100%" :
                              L"拼接定位失败，请向回滚动一点") :
            L"滚轮滚动 · Enter 完成 · Ctrl+S 另存为";
        RECT caption = {MulDiv(6,s->dpi,96),0,view.right,view.bottom};
        for (int i=UNDO_TOOL;i<=CANCEL_TOOL;i++)
            if (!IsRectEmpty(&s->items[i])) caption.right=min(caption.right,s->items[i].left-4);
        SetBkMode(dc,TRANSPARENT);
        SetTextColor(dc,s->dark ? PANEL : INK);
        DrawTextW(dc,status,-1,&caption,DT_SINGLELINE|DT_VCENTER|DT_END_ELLIPSIS|DT_NOPREFIX);
        return;
    }
    BitBlt(dc, 0, 0, s->desktop.width, s->desktop.height, s->shade.dc, 0, 0, SRCCOPY);
    bool selected = !IsRectEmpty(&s->area);
    RECT r = selected ? s->area : s->hoverArea;
    if (IsRectEmpty(&r)) {
        return;
    }
    int w = r.right - r.left, h = r.bottom - r.top;
    if (selected && s->drag != SELECTING && compose(s) == 0) {
        BitBlt(dc, r.left, r.top, w, h, s->canvas.dc, 0, 0, SRCCOPY);
    } else {
        BitBlt(dc, r.left, r.top, w, h, s->desktop.dc, r.left, r.top, SRCCOPY);
    }
    paint_handles(s, dc, r);
    wchar_t size[64];
    swprintf(size, 64, L"%d × %d", w, h);
    int y = r.top >= 30 ? r.top - 29 : r.top + 6;
    int x = limit(r.left, 0, s->desktop.width - 125);
    RECT badge = {x, y, x + 124, y + 24};
    panel(dc, badge, INK, 7);
    label(dc, badge, size, PANEL);
    paint_picker(s, dc);
    if (selected && s->drag == IDLE) {
        paint_bar(s, dc);
        paint_palette(s,dc);
    }
    if (s->armed) {
        RECT tip = {s->monitor.left + 15, s->monitor.top + 16, s->monitor.left + 245, s->monitor.top + 52};
        panel(dc, tip, INK, 8);
        label(dc, tip, s->cancelKey == VK_ESCAPE ? L"再按 Esc 放弃标注" : L"再次右键以放弃标注", PANEL);
    }
}
/* 每条历史记录是一份独立标注版本，重做分支仅在提交后丢弃。 */
static void commit_mark(Snip *s)
{
    Document *d = &s->doc;
    if (!d->editing) {
        return;
    }
    d->editing = false;
    if (d->count == MAX_MARKS) {
        MessageBoxW(s->window, L"标注步骤已达上限，请先保存截图。", L"MyRDP", MB_OK);
        return;
    }
    Mark *m = &d->draft;
    if (m->pen.tool == TEXT_TOOL && !m->deleted) {
        HDC dc = GetDC(s->window);
        HFONT font = CreateFontIndirectW(&m->pen.font);
        HGDIOBJ previous = SelectObject(dc, font);
        RECT box = {0, 0, max(20, s->area.right - s->area.left - m->a.x - 6), 0};
        DrawTextW(dc, m->text, -1, &box, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
        SelectObject(dc, previous);
        DeleteObject(font);
        ReleaseDC(s->window, dc);
        m->b = (POINT){m->a.x + box.right + 3, m->a.y + box.bottom + 2};
    }
    if (m->pen.tool == NUMBER_MARK && !m->deleted) measure_badge(m,s->canvas.dc);
    d->history[d->count] = d->draft;
    d->selected = d->draft.deleted ? -1 : d->count;
    d->total = ++d->count;
    s->dirty = true;
}

/* 用原生编辑框处理输入法，点空白处或工具栏完成编辑。 */
static void finish_text(Snip *s, bool discard)
{
    if (!s->edit) {
        return;
    }
    Mark *m = &s->doc.draft;
    int length = GetWindowTextW(s->edit, m->text, 1024);
    DestroyWindow(s->edit);
    s->edit = NULL;
    DeleteObject(s->editFont);
    s->editFont = NULL;
    SetFocus(s->window);
    if (!discard && !length && s->doc.selected >= 0) {
        m->deleted = true;
        commit_mark(s);
        return;
    }
    if (discard || !length) {
        s->doc.editing = false;
        s->dirty = true;
        return;
    }
    commit_mark(s);
}

static LRESULT CALLBACK edit_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp, UINT_PTR id, DWORD_PTR data)
{
    Snip *s = (Snip *)data;
    if (msg == WM_KEYDOWN && wp == VK_RETURN && !(GetKeyState(VK_SHIFT) & 0x8000)) {
        finish_text(s, false);
        InvalidateRect(s->window, NULL, FALSE);
        return 0;
    }
    if ((msg == WM_KEYDOWN && wp == VK_ESCAPE) || msg == WM_RBUTTONDOWN) {
        return SendMessageW(GetParent(hwnd), msg, wp, lp);
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, edit_proc, id);
    }
    return DefSubclassProc(hwnd, msg, wp, lp);
}

/* 编辑框是窗口子控件，支持系统中文输入法和多行换行。 */
static void start_text(Snip *s)
{
    Mark *m = &s->doc.draft;
    int x = s->area.left + m->a.x, y = s->area.top + m->a.y;
    int w = max(48, s->area.right - x), h = max(36, abs(m->pen.font.lfHeight) * 2);
    x = min(x, s->desktop.width - w);
    y = min(y, s->desktop.height - h);
    s->edit = CreateWindowExW(0, L"EDIT", m->text, WS_CHILD | WS_VISIBLE | WS_BORDER | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
                              x, y, w, h, s->window, NULL, GetModuleHandleW(NULL), NULL);
    if (!s->edit) {
        s->doc.editing = false;
        return;
    }
    SetWindowSubclass(s->edit, edit_proc, 1, (DWORD_PTR)s);
    SendMessageW(s->edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, 0);
    s->editFont = CreateFontIndirectW(&m->pen.font);
    SendMessageW(s->edit, WM_SETFONT, (WPARAM)s->editFont, TRUE);
    SendMessageW(s->edit, EM_SETLIMITTEXT, m->pen.tool == NUMBER_MARK ? 4 : 1023, 0);
    SendMessageW(s->edit, EM_SETSEL, 0, -1);
    SetForegroundWindow(s->window);
    SetFocus(s->edit);
    SendMessageW(s->window, WM_COMMAND, MAKEWPARAM(0, EN_CHANGE), (LPARAM)s->edit);
}

/* A focused FreeRDP frame consumes key events before RegisterHotKey sees them. */
BOOL snip_scroll_key(UINT key, UINT modifiers, BOOL down)
{
    Snip *s = g_snip;
    if (!s || !s->scrolling || s->modal) return FALSE;
    int tool = -1;
    if (!modifiers && key == VK_RETURN) tool = COPY_TOOL;
    if (!modifiers && key == VK_ESCAPE) tool = CANCEL_TOOL;
    if (modifiers == MOD_CONTROL && key == 'Z') tool = UNDO_TOOL;
    if (modifiers == MOD_CONTROL && key == 'S') tool = SAVE_AS;
    if (tool < 0) return FALSE;
    if (down) PostMessageW(s->window,WM_HOTKEY,tool,0);
    return TRUE;
}

/* Separate click-through thumbnail, anchored to the bottom of the viewport. */
static LRESULT CALLBACK preview_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_ERASEBKGND) return TRUE;
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT r;
        GetClientRect(hwnd, &r);
        if (g_snip && g_snip->scrollTip == hwnd) {
            wchar_t tip[64]={0};
            GetWindowTextW(hwnd,tip,64);
            SelectObject(dc,g_snip->font);
            panel(dc,r,g_snip->dark ? PANEL : INK,0);
            label(dc,r,tip,g_snip->dark ? INK : PANEL);
        } else if (g_snip && g_snip->scrolling) {
            Image *im = &g_snip->scroll;
            Image thumb = {0};
            int w = r.right-2, h = r.bottom-2;
            if (!image_create(&thumb,w,h)) {
                for (int y=0;y<h;y++) {
                    const uint32_t *row = im->data+(y*im->height/h)*im->width;
                    for (int x=0;x<w;x++) thumb.data[y*w+x]=row[x*im->width/w];
                }
                BitBlt(dc,1,1,w,h,thumb.dc,0,0,SRCCOPY);
                image_free(&thumb);
            }
            FrameRect(dc,&r,GetStockObject(GRAY_BRUSH));
        }
        EndPaint(hwnd,&ps);
        return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

static void scroll_tip(Snip *s)
{
    if (!s->scrolling || s->hover<0) return;
    WNDCLASSW wc = {0};
    wc.lpfnWndProc=preview_proc;
    wc.hInstance=GetModuleHandleW(NULL);
    wc.lpszClassName=L"MyRDP.SnipScrollTip";
    if (!s->scrollTip) {
        RegisterClassW(&wc);
        s->scrollTip=CreateWindowExW(WS_EX_LAYERED|WS_EX_TOPMOST|WS_EX_NOACTIVATE|WS_EX_TOOLWINDOW|WS_EX_TRANSPARENT,
            wc.lpszClassName,NULL,WS_POPUP,0,0,0,0,s->window,NULL,wc.hInstance,NULL);
        if (!s->scrollTip) return;
        SetLayeredWindowAttributes(s->scrollTip,0,255,LWA_ALPHA);
    }
    const wchar_t *text = s->hover==UNDO_TOOL ? L"撤销  Ctrl+Z" : s->hover==SAVE_AS ? L"另存为  Ctrl+S" :
                          s->hover==COPY_TOOL ? L"完成（复制并保存）  Enter" : L"取消  Esc";
    RECT bar;
    GetWindowRect(s->window,&bar);
    int gap=MulDiv(6,s->dpi,96), h=MulDiv(28,s->dpi,96);
    int w=MulDiv(s->hover==COPY_TOOL?200:118,s->dpi,96);
    int x=bar.left+(s->items[s->hover].left+s->items[s->hover].right-w)/2;
    int y=bar.top>=s->origin.y+s->area.bottom ? bar.bottom+gap : bar.top-gap-h;
    if (y<s->origin.y+s->monitor.top || y+h>s->origin.y+s->monitor.bottom) {
        if (!SetWindowDisplayAffinity(s->scrollTip,0x11)) return;
        y=y<bar.top ? bar.bottom+gap : bar.top-gap-h;
    }
    x=limit(x,s->origin.x+s->monitor.left,s->origin.x+s->monitor.right-w);
    SetWindowTextW(s->scrollTip,text);
    HRGN region=CreateRoundRectRgn(0,0,w+1,h+1,2*gap,2*gap);
    if (region && !SetWindowRgn(s->scrollTip,region,FALSE)) DeleteObject(region);
    SetWindowPos(s->scrollTip,HWND_TOPMOST,x,y,w,h,SWP_NOACTIVATE|SWP_SHOWWINDOW);
    InvalidateRect(s->scrollTip,NULL,FALSE);
}

static void position_preview(Snip *s)
{
    RECT v = s->monitor, r = s->area;
    int gap = MulDiv(10,s->dpi,96);
    bool right = v.right-r.right >= r.left-v.left;
    int room = (right ? v.right-r.right : r.left-v.left) - 2*gap;
    if (room < MulDiv(120,s->dpi,96)) return;
    int pad = MulDiv(6,s->dpi,96);
    int width = min(room, MulDiv(240,s->dpi,96));
    int height = min(v.bottom-v.top-2*gap,limit(r.bottom-r.top,MulDiv(120,s->dpi,96),MulDiv(560,s->dpi,96)));
    double scale = fmin((double)(width-2*pad)/s->scroll.width,(double)(height-2*pad)/s->scroll.height);
    int w = max(1,(int)(s->scroll.width*scale));
    int h = max(1,(int)(s->scroll.height*scale));
    int x = (right ? r.right+gap : r.left-gap-width)+(width-w)/2;
    int y = limit(r.bottom-height,v.top+gap,v.bottom-gap-height)+height-pad-h;
    if (!s->preview) {
        WNDCLASSW wc = {0};
        wc.lpfnWndProc = preview_proc;
        wc.hInstance = GetModuleHandleW(NULL);
        wc.lpszClassName = L"MyRDP.SnipPreview";
        if (!RegisterClassW(&wc) && GetLastError()!=ERROR_CLASS_ALREADY_EXISTS) return;
        s->preview = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE |
            WS_EX_TOOLWINDOW | WS_EX_TOPMOST,wc.lpszClassName,NULL,WS_POPUP,
            0,0,0,0,s->window,NULL,wc.hInstance,NULL);
        if (!s->preview) return;
        SetLayeredWindowAttributes(s->preview,0,255,LWA_ALPHA);
    }
    SetWindowPos(s->preview,HWND_TOPMOST,s->origin.x+x-1,s->origin.y+y-1,w+2,h+2,SWP_NOACTIVATE | SWP_SHOWWINDOW);
    InvalidateRect(s->preview,NULL,FALSE);
}

/* 重新获取视口，拼接失败时保留最近一次成功的长图。 */
static void scroll_tick(Snip *s)
{
    if (s->atLimit) return;
    HDC dc = GetDC(NULL);
    if (!dc) {
        return;
    }
    BOOL ok = BitBlt(s->frame.dc, 0, 0, s->frame.width, s->frame.height, dc, s->origin.x + s->area.left,
                     s->origin.y + s->area.top, SRCCOPY | CAPTUREBLT);
    ReleaseDC(NULL, dc);
    if (!ok) {
        return;
    }
    DWORD status = stitch_push(&s->stitch,&s->scroll,&s->frame);
    bool error = s->scrollError;
    s->failRun = status == ERROR_INVALID_DATA ? s->failRun+1 : 0;
    s->scrollError = s->failRun >= 2;
    if (status == ERROR_SUCCESS) {
        ++s->segmentCount;
        position_preview(s);
    } else if (status == ERROR_FILE_TOO_LARGE || status == ERROR_NOT_ENOUGH_MEMORY) {
        s->atLimit = true;
        KillTimer(s->window,TIMER_SCROLL);
    } else if (error == s->scrollError && s->failRun != 4) return;
    InvalidateRect(s->window, NULL, FALSE);
}

/* 只保留缩略图和输出工具条，视口本身交还给被截应用滚动。 */
static LRESULT CALLBACK border_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    if (msg == WM_PAINT) {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd,&ps);
        SetDCBrushColor(dc,RGB(26,115,232));
        FillRect(dc,&ps.rcPaint,GetStockObject(DC_BRUSH));
        EndPaint(hwnd,&ps);
        return 0;
    }
    return DefWindowProcW(hwnd,msg,wp,lp);
}

static void scroll_keys(HWND hwnd, bool on)
{
    if (on) {
        RegisterHotKey(hwnd,COPY_TOOL,MOD_NOREPEAT,VK_RETURN);
        RegisterHotKey(hwnd,CANCEL_TOOL,MOD_NOREPEAT,VK_ESCAPE);
        RegisterHotKey(hwnd,UNDO_TOOL,MOD_CONTROL|MOD_NOREPEAT,'Z');
        RegisterHotKey(hwnd,SAVE_AS,MOD_CONTROL|MOD_NOREPEAT,'S');
    } else {
        UnregisterHotKey(hwnd,COPY_TOOL);
        UnregisterHotKey(hwnd,CANCEL_TOOL);
        UnregisterHotKey(hwnd,UNDO_TOOL);
        UnregisterHotKey(hwnd,SAVE_AS);
    }
}

static void start_scroll(Snip *s)
{
    if (compose(s)) {
        return;
    }
    RECT r = s->area, v = s->monitor;
    int width = min(v.right-v.left,limit(r.right-r.left,MulDiv(470,s->dpi,96),MulDiv(760,s->dpi,96)));
    int height = MulDiv(40,s->dpi,96), margin = MulDiv(6,s->dpi,96);
    int x = limit((r.left+r.right-width)/2, v.left, v.right-width);
    int y = r.bottom + margin;
    if (y + height > v.bottom) y = r.top - height - margin;
    if (y < v.top) {
        if (!SetWindowDisplayAffinity(s->window, 0x11)) {
            MessageBoxW(s->window, L"请在选区上方或下方留出操作条位置。", L"MyRDP", MB_OK);
            return;
        }
        y = v.top;
    }
    if (image_create(&s->frame, s->canvas.width, s->canvas.height) ||
        image_create(&s->scroll, s->canvas.width, s->canvas.height)) {
        image_free(&s->frame);
        image_free(&s->scroll);
        return;
    }
    BitBlt(s->scroll.dc, 0, 0, s->scroll.width, s->scroll.height, s->desktop.dc, r.left, r.top, SRCCOPY);
    s->visible = (1u << UNDO_TOOL) | (1u << COPY_TOOL) | (1u << SAVE_AS) | (1u << CANCEL_TOOL);
    s->scrolling = true;
    s->hover = -1;
    SetWindowPos(s->window, HWND_TOPMOST, s->origin.x + x, s->origin.y + y, width, height, SWP_SHOWWINDOW);
    layout_bar(s);
    /* A hollow, click-through outline stays outside the sampled rectangle. */
    int w = s->frame.width, h = s->frame.height, e = MulDiv(2,s->dpi,96);
    int curve = MulDiv(16,s->dpi,96);
    HRGN bar = CreateRoundRectRgn(0,0,width+1,height+1,curve,curve);
    if (bar && !SetWindowRgn(s->window,bar,TRUE)) DeleteObject(bar);
    WNDCLASSW wc = {0};
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MyRDP.SnipBorder";
    wc.lpfnWndProc = border_proc;
    RegisterClassW(&wc);
    s->border = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TOPMOST,
        wc.lpszClassName, NULL, WS_POPUP, s->origin.x+r.left-e, s->origin.y+r.top-e,
        w+2*e, h+2*e, s->window, NULL, GetModuleHandleW(NULL), NULL);
    if (s->border) {
        HRGN outer = CreateRectRgn(0,0,w+2*e,h+2*e), inner = CreateRectRgn(e,e,w+e,h+e);
        if (outer && inner && CombineRgn(outer,outer,inner,RGN_DIFF) != ERROR &&
            SetWindowRgn(s->border,outer,FALSE)) {
            SetLayeredWindowAttributes(s->border,0,255,LWA_ALPHA);
            ShowWindow(s->border,SW_SHOWNOACTIVATE);
        } else if (outer) DeleteObject(outer);
        if (inner) DeleteObject(inner);
    }
    GdiFlush();
    position_preview(s);
    scroll_keys(s->window,true);
    SetTimer(s->window, TIMER_SCROLL, 90, NULL);
}

/* 路径选择完全由本机对话框处理。 */
static HRESULT save_picture(Snip *s, const Image *image)
{
    wchar_t path[MAX_PATH] = {0}, name[80];
    SYSTEMTIME now;
    GetLocalTime(&now);
    swprintf(name, 80, L"MyRDP_%04u%02u%02u_%02u%02u%02u_%03u.png", now.wYear, now.wMonth, now.wDay, now.wHour,
             now.wMinute, now.wSecond, now.wMilliseconds);
    wcscpy(path, name);
    OPENFILENAMEW opts = {0};
    opts.lStructSize = sizeof(opts);
    opts.hwndOwner = s->window;
    opts.lpstrFilter = L"PNG 图片\0*.png\0JPEG 图片\0*.jpg;*.jpeg\0\0";
    opts.lpstrFile = path;
    opts.nMaxFile = MAX_PATH;
    opts.lpstrDefExt = L"png";
    opts.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&opts)) {
        return CommDlgExtendedError() ? E_FAIL : S_FALSE;
    }
    wchar_t *ext = wcsrchr(path, L'.');
    if (opts.nFilterIndex == 2 && ext && !_wcsicmp(ext, L".png")) {
        wcscpy(ext, L".jpg");
        if (GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES &&
            MessageBoxW(s->window, L"同名 JPEG 文件已存在，是否替换？", L"MyRDP", MB_YESNO) != IDYES) {
            return S_FALSE;
        }
    }
    return image_save(image, path);
}

/* AirSnip longshot::run: Enter copies and saves a PNG. Never replace an existing capture. */
static HRESULT save_longshot(const Image *image)
{
    wchar_t home[MAX_PATH], dir[MAX_PATH], file[MAX_PATH], temp[MAX_PATH];
    DWORD n=GetEnvironmentVariableW(L"USERPROFILE",home,MAX_PATH);
    if (!n || n>MAX_PATH-80) return E_FAIL;
    swprintf(dir,MAX_PATH,L"%ls\\Pictures\\airsnip",home);
    int result=SHCreateDirectoryExW(NULL,dir,NULL);
    if (result!=ERROR_SUCCESS && result!=ERROR_ALREADY_EXISTS) return HRESULT_FROM_WIN32(result);
    if (!GetTempFileNameW(dir,L"sn",0,temp)) return HRESULT_FROM_WIN32(GetLastError());
    SYSTEMTIME t;
    GetLocalTime(&t);
    HRESULT hr=image_save(image,temp);
    if (SUCCEEDED(hr)) {
        for (int i=0;i<1000;i++) {
            wchar_t suffix[12]={0};
            if (i) swprintf(suffix,12,L"-%d",i);
            swprintf(file,MAX_PATH,L"%ls\\airsnip-%04u%02u%02u-%02u%02u%02u%ls.png",dir,
                t.wYear,t.wMonth,t.wDay,t.wHour,t.wMinute,t.wSecond,suffix);
            if (MoveFileW(temp,file)) return S_OK;
            DWORD error=GetLastError();
            hr=HRESULT_FROM_WIN32(error);
            if (error!=ERROR_ALREADY_EXISTS && error!=ERROR_FILE_EXISTS) break;
        }
    }
    DeleteFileW(temp);
    return hr;
}

/* 只导出合成图，失败或取消保存时保持选区。 */
static void output_image(Snip *s, int tool)
{
    if (s->scrolling) {
        scroll_tick(s);
    } else if (compose(s)) {
        MessageBoxW(s->window, L"选区太大，无法创建图片。", L"MyRDP", MB_OK);
        return;
    }
    const Image *image = s->scrolling ? &s->scroll : &s->canvas;
    s->modal = true;
    if (s->scrolling) scroll_keys(s->window,false);
    HRESULT hr = tool == SAVE_AS ? save_picture(s,image) : S_OK;
    HRESULT copy = S_OK;
    if (hr == S_OK && (tool == COPY_TOOL || s->scrolling))
        copy = HRESULT_FROM_WIN32(image_copy(s->window,image));
    if (s->scrolling && tool == COPY_TOOL) hr = save_longshot(image);
    if (FAILED(hr) || FAILED(copy)) {
        const wchar_t *reason = FAILED(hr) && FAILED(copy) ? L"复制和保存均失败，请重试。" :
            FAILED(hr) ? (s->scrolling && tool == COPY_TOOL ? L"已复制，自动保存失败，请另存为。" :
                          L"图片保存失败，请检查路径。") :
            s->scrolling ? L"图片已保存，剪贴板被占用。" : L"剪贴板被占用，请重试。";
        MessageBoxW(s->window,reason,L"MyRDP",MB_ICONERROR);
        if (FAILED(copy)) hr=copy;
    }
    s->modal = false;
    if (s->scrolling && hr != S_OK) scroll_keys(s->window,true);
    if (hr == S_OK) {
        PostMessageW(s->window, WM_CLOSE, 0, 0);
    }
}

/* 有标注时先提示一次，避免误触关闭。 */
static void cancel_snip(Snip *s, UINT key)
{
    if (s->scrolling) {
        PostMessageW(s->window,WM_CLOSE,0,0);
        return;
    }
    if (s->edit) {
        finish_text(s, key == VK_ESCAPE);
        return;
    }
    if (s->drag != IDLE) {
        ReleaseCapture();
        return;
    }
    ULONGLONG now = GetTickCount64();
    if ((s->doc.count || s->segmentCount) && (!s->armed || s->cancelKey != key || now - s->cancelTime > 2000)) {
        s->cancelKey = key;
        s->cancelTime = now;
        s->armed = true;
        SetTimer(s->window, TIMER_CANCEL, 2000, NULL);
    } else {
        PostMessageW(s->window, WM_CLOSE, 0, 0);
    }
}

/* 颜色和字体弹窗只更新当前样式，不额外注册按键。 */
static void set_style(Snip *s, int tool, bool twice)
{
    PenStyle *pen = &s->pen;
    if (tool == COLOR_ONE || tool == COLOR_TWO) {
        s->activeColor = tool;
        s->baseColor = s->colors[tool-COLOR_ONE];
        if (twice) {
            open_palette(s);
            return;
        }
        pen->gradient = false;
        pen->color = s->baseColor;
    } else if (tool == GRADIENT_TOOL) {
        if (twice) ++s->nextGradient;
        pen->gradient = true;
        s->activeColor = tool;
        pen->color = s->baseColor;
        pen->gradientIndex = s->nextGradient;
    } else if (tool == FILL_TOOL) {
        pen->filled = !pen->filled;
    } else if (tool == STROKE) {
        HMENU menu = CreatePopupMenu();
        if (!menu) {
            return;
        }
        const wchar_t *names[] = {L"实线", L"虚线", L"点划线"};
        const int styles[] = {PS_SOLID, PS_DASH, PS_DASHDOT};
        for (int i = 0; i < 3; i++) {
            AppendMenuW(menu, MF_STRING | (pen->style == styles[i] ? MF_CHECKED : 0), i + 1, names[i]);
        }
        RECT r = s->items[STROKE];
        int choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, r.left + s->origin.x, r.bottom + s->origin.y, 0,
                                    s->window, NULL);
        DestroyMenu(menu);
        if (!choice) {
            return;
        }
        pen->style = styles[choice - 1];
    } else if (tool == BOLD_TOOL) {
        pen->font.lfWeight = pen->font.lfWeight >= FW_BOLD ? FW_NORMAL : FW_BOLD;
    } else if (tool == ITALIC_TOOL) {
        pen->font.lfItalic = !pen->font.lfItalic;
    } else if (tool == SMALLER_TOOL || tool == LARGER_TOOL) {
        pen->font.lfHeight = limit(pen->font.lfHeight + (tool == SMALLER_TOOL ? 2 : -2), -160, -10);
    } else if (tool == FONT_TOOL) {
        CHOOSEFONTW cf = {0};
        cf.lStructSize = sizeof(cf);
        cf.hwndOwner = s->window;
        cf.lpLogFont = &pen->font;
        cf.Flags = CF_SCREENFONTS | CF_INITTOLOGFONTSTRUCT | CF_NOSCRIPTSEL;
        if (!ChooseFontW(&cf)) {
            return;
        }
    }
    if (s->edit) {
        Mark *m = &s->doc.draft;
        m->pen.color = pen->color;
        m->pen.font = pen->font;
        HFONT font = CreateFontIndirectW(&m->pen.font);
        if (font) {
            SendMessageW(s->edit, WM_SETFONT, (WPARAM)font, TRUE);
            DeleteObject(s->editFont);
            s->editFont = font;
        }
        SendMessageW(s->window, WM_COMMAND, MAKEWPARAM(0, EN_CHANGE), (LPARAM)s->edit);
        SetFocus(s->edit);
        return;
    }
    if (s->doc.selected >= 0) {
        Mark *m = &s->doc.draft;
        *m = s->doc.history[s->doc.selected];
        int old = m->pen.tool;
        m->pen = *pen;
        m->pen.tool = old;
        if (!gradient_available(s)) m->pen.gradient = false;
        s->doc.editing = true;
        commit_mark(s);
    }
}

/* 工具按钮是命令的唯一入口；双击空白复制和右键退出由鼠标直接分派。 */
static void click_tool(Snip *s, int tool, bool twice)
{
    Document *d = &s->doc;
    if (tool == GRADIENT_TOOL && !gradient_available(s)) return;
    if (tool != CANCEL_TOOL) {
        s->armed = false;
    }
    if (twice && (tool < COLOR_ONE || tool > GRADIENT_TOOL) && tool != CANCEL_TOOL) {
        return;
    }
    if (tool == CANCEL_TOOL) {
        cancel_snip(s, VK_LBUTTON);
    } else if (tool >= COPY_TOOL && tool <= SAVE_AS) {
        output_image(s, tool);
    } else if (s->scrolling) {
        if (tool == UNDO_TOOL && stitch_undo(s->stitch,&s->scroll)) {
            --s->segmentCount;
            position_preview(s);
            s->failRun = 0;
            s->scrollError = false;
            if (s->atLimit) SetTimer(s->window,TIMER_SCROLL,90,NULL);
            s->atLimit = false;
        }
    } else if (tool == LONG_SHOT) {
        start_scroll(s);
    } else if (tool == UNDO_TOOL || tool == REDO_TOOL) {
        d->count = limit(d->count + (tool == UNDO_TOOL ? -1 : 1), 0, d->total);
        d->selected = -1;
        s->dirty = true;
    } else if (tool <= PENCIL) {
        s->pen.tool = tool;
        d->selected = -1;
    } else {
        s->modal = true;
        set_style(s, tool, twice);
        s->modal = false;
    }
}
/* 选区边缘和角点优先于标注命中，位标志允许同时调整两个方向。 */
static int edge_at(RECT r, POINT p)
{
    if (IsRectEmpty(&r)) {
        return 0;
    }
    RECT outer = r;
    InflateRect(&outer, 6, 6);
    if (!PtInRect(&outer, p)) {
        return 0;
    }
    return (abs(p.x - r.left) <= 5    ? 1
            : abs(p.x - r.right) <= 5 ? 2
                                      : 0) |
           (abs(p.y - r.top) <= 5      ? 4
            : abs(p.y - r.bottom) <= 5 ? 8
                                       : 0);
}

/* 以最近一次编辑的标注为优先目标。 */
static int hit_mark(const Document *d, POINT p)
{
    for (int i = d->count - 1; i >= 0; i--) {
        if (!mark_current(d, i)) {
            continue;
        }
        const Mark *m = &d->history[i];
        RECT r = mark_bounds(m);
        InflateRect(&r, 5, 5);
        if (!PtInRect(&r, p)) {
            continue;
        }
        if ((m->pen.tool == BOX || m->pen.tool == OVAL) && !m->pen.filled) {
            InflateRect(&r, -10, -10);
            if (PtInRect(&r, p)) {
                continue;
            }
        }
        return i;
    }
    return -1;
}

/* 初始直线按三等分布置两个贝塞尔控制点。 */
static void straight_line(Mark *m)
{
    for (int i = 0; i < 2; i++) {
        m->curve[i].x = m->a.x + (m->b.x - m->a.x) * (i + 1) / 3;
        m->curve[i].y = m->a.y + (m->b.y - m->a.y) * (i + 1) / 3;
    }
}

/* 在选区相对坐标下创建对象，工具切换不会重置笔画属性。 */
static void new_mark(Snip *s, POINT p)
{
    Document *d = &s->doc;
    Mark *m = &d->draft;
    *m = (Mark){0};
    m->id = d->count + 1;
    m->pen = s->pen;
    if (m->pen.gradient) {
        if (m->pen.tool == TEXT_TOOL || m->pen.tool == BLUR_AREA || m->pen.tool == SPOTLIGHT)
            m->pen.gradient = false;
        else
            m->pen.gradientIndex = s->nextGradient++;
    }
    m->a = m->b = p;
    d->editing = true;
    d->selected = -1;
    if (m->pen.tool == PENCIL) {
        m->path[m->points++] = p;
    }
    if (m->pen.tool == NUMBER_MARK) {
        int n = 1;
        for (int i = 0; i < d->count; i++) {
            if (mark_current(d, i) && d->history[i].pen.tool == NUMBER_MARK) {
                ++n;
            }
        }
        swprintf(m->text, 1024, L"%d", n);
        measure_badge(m,s->canvas.dc);
        straight_line(m);
    }
    if (m->pen.tool == TEXT_TOOL) {
        start_text(s);
    } else {
        s->drag = DRAWING;
    }
}

/* 选中对象的圆角和曲线手柄可直接拖动。 */
static bool start_handle(Snip *s, POINT p, bool twice)
{
    Document *d = &s->doc;
    if (d->selected < 0) {
        return false;
    }
    Mark *m = &d->history[d->selected];
    if (m->pen.tool == ARROW) {
        for (int i = 0; i < 2; i++) {
            if (abs(p.x - m->curve[i].x) <= 7 && abs(p.y - m->curve[i].y) <= 7) {
                d->draft = *m;
                d->editing = true;
                if (twice) {
                    straight_line(&d->draft);
                    commit_mark(s);
                } else {
                    s->edge = i;
                    s->drag = BEND;
                }
                return true;
            }
        }
    } else if (m->pen.tool == BOX || m->pen.tool == BLUR_AREA || m->pen.tool == SPOTLIGHT) {
        RECT r = mark_bounds(m);
        if (abs(p.x - r.left - 9 - m->pen.radius) <= 6 && abs(p.y - r.top - 9) <= 6) {
            d->draft = *m;
            d->editing = true;
            s->drag = ROUNDING;
            return true;
        }
    }
    return false;
}

/* 分派左键操作，按钮热区优先，标注只能从选区内部起笔。 */
static void mouse_down(Snip *s, POINT p, bool twice)
{
    int tool = hit_button(s, p);
    if (s->edit && tool == GRADIENT_TOOL) return;
    if (s->edit && (tool == FONT_TOOL || tool >= BOLD_TOOL || tool == COLOR_ONE || tool == COLOR_TWO)) {
        s->modal = true;
        set_style(s, tool, twice);
        s->modal = false;
        return;
    }
    if (s->edit) {
        finish_text(s, tool == CANCEL_TOOL);
        if (tool < 0) return;
    }
    if (tool >= 0) {
        click_tool(s, tool, twice);
        return;
    }
    if (s->scrolling) {
        return;
    }
    if (!IsRectEmpty(&s->area) && PtInRect(&s->bar, p)) {
        return;
    }
    s->armed = false;
    s->hint = false;
    s->initial = s->area;
    s->start = s->last = p;
    s->edge = edge_at(s->area, p);
    Document *d = &s->doc;
    POINT local = {p.x - s->area.left, p.y - s->area.top};
    if (d->selected >= 0 && PtInRect(&s->remove, p)) {
        d->draft = d->history[d->selected];
        d->draft.deleted = true;
        d->editing = true;
        commit_mark(s);
        return;
    }
    if (s->edge) {
        s->drag = RESIZING;
    } else if (!PtInRect(&s->area, p)) {
        if (d->count) {
            return;
        }
        if (!IsRectEmpty(&s->area) || !PtInRect(&s->hoverArea, p)) {
            s->hoverArea = snap_window(s, p);
        }
        SetRectEmpty(&s->area);
        s->drag = SELECTING;
    } else if (!start_handle(s, local, twice)) {
        int index = hit_mark(d, local);
        if (index >= 0 && (twice || s->pen.tool == MOVE_AREA || index == d->selected)) {
            d->selected = index;
            d->draft = d->history[index];
            int kind = d->draft.pen.tool;
            s->pen = d->draft.pen;
            s->baseColor = s->pen.color;
            s->activeColor = s->pen.gradient ? GRADIENT_TOOL : s->pen.color == s->colors[1] ? COLOR_TWO : COLOR_ONE;
            s->pen.tool = MOVE_AREA;
            if (twice && (kind == TEXT_TOOL || kind == NUMBER_MARK)) {
                d->editing = true;
                start_text(s);
            } else {
                s->drag = DRAG_MARK;
            }
        } else if (twice && index < 0) {
            output_image(s, COPY_TOOL);
            return;
        } else if (s->pen.tool == MOVE_AREA) {
            d->selected = -1;
            s->drag = MOVING;
        } else {
            new_mark(s, local);
        }
    }
    if (s->drag != IDLE) {
        SetCapture(s->window);
    }
    s->dirty = true;
}

/* 框选范围允许反向拖动，调整手柄至少保留一像素。 */
static void drag_area(Snip *s, POINT p)
{
    RECT r = s->initial;
    p.x = limit(p.x, 0, s->desktop.width);
    p.y = limit(p.y, 0, s->desktop.height);
    if (s->drag == SELECTING) {
        r = (RECT){min(s->start.x, p.x), min(s->start.y, p.y), max(s->start.x, p.x), max(s->start.y, p.y)};
    } else if (s->drag == MOVING) {
        int dx = limit(p.x - s->start.x, -r.left, s->desktop.width - r.right);
        int dy = limit(p.y - s->start.y, -r.top, s->desktop.height - r.bottom);
        OffsetRect(&r, dx, dy);
    } else {
        if (s->edge & 1) {
            r.left = min(r.right - 1, p.x);
        }
        if (s->edge & 2) {
            r.right = max(r.left + 1, p.x);
        }
        if (s->edge & 4) {
            r.top = min(r.bottom - 1, p.y);
        }
        if (s->edge & 8) {
            r.bottom = max(r.top + 1, p.y);
        }
        int dx = s->area.left - r.left, dy = s->area.top - r.top;
        if (dx || dy) {
            for (int i = 0; i < s->doc.total; i++) {
                mark_move(&s->doc.history[i], dx, dy);
            }
        }
    }
    s->area = r;
}

/* 连续拖动仅更新草稿，松手时才新增一个撤销步骤。 */
static void drag_mouse(Snip *s, POINT p)
{
    if (s->drag == IDLE || (p.x == s->last.x && p.y == s->last.y)) {
        return;
    }
    Mark *m = &s->doc.draft;
    POINT q = {limit(p.x - s->area.left, 0, s->area.right - s->area.left),
               limit(p.y - s->area.top, 0, s->area.bottom - s->area.top)};
    if (s->drag == DRAWING) {
        m->b = q;
        straight_line(m);
        if (m->pen.tool == PENCIL) {
            if (m->points == MAX_POINTS) {
                for (int i = 0; i < MAX_POINTS / 2; i++) {
                    m->path[i] = m->path[2 * i];
                }
                m->points /= 2;
            }
            m->path[m->points++] = q;
        }
    } else if (s->drag == DRAG_MARK) {
        s->doc.editing = true;
        mark_move(m, p.x - s->last.x, p.y - s->last.y);
    } else if (s->drag == BEND) {
        m->curve[s->edge] = q;
    } else if (s->drag == ROUNDING) {
        RECT r = mark_bounds(m);
        m->pen.radius = limit(q.x - r.left - 9, 0, min(r.right - r.left, r.bottom - r.top) / 2);
    } else {
        drag_area(s, p);
    }
    s->last = p;
    s->dirty = true;
}

/* 无拖动的单击选择鼠标下方窗口，完成后进入移动模式。 */
static void mouse_up(Snip *s, POINT p)
{
    if (s->drag == IDLE) {
        return;
    }
    drag_mouse(s, p);
    if (s->drag == SELECTING) {
        if (IsRectEmpty(&s->area) || (abs(p.x - s->start.x) < 3 && abs(p.y - s->start.y) < 3)) {
            s->area = s->hoverArea;
        }
        s->pen.tool = MOVE_AREA;
    }
    if (s->doc.editing) {
        commit_mark(s);
    }
    POINT center = {(s->area.left + s->area.right) / 2, (s->area.top + s->area.bottom) / 2};
    s->monitor = monitor_at(s, center);
    s->drag = IDLE;
    update_picker(s, p);
    s->dirty = true;
    ReleaseCapture();
    layout_bar(s);
}

/* 光标移动只在热区、吸附区域或拖动内容变化时重绘。 */
static void mouse_move(Snip *s, POINT p)
{
    if (s->drag != IDLE) {
        drag_mouse(s, p);
        InvalidateRect(s->window, NULL, FALSE);
        return;
    }
    if (IsRectEmpty(&s->area)) {
        RECT r = snap_window(s, p);
        if (!PtInRect(&s->hoverArea, p) || !EqualRect(&r, &s->snapParent)) {
            s->snapParent = r;
            s->hoverArea = r;
            InvalidateRect(s->window, NULL, FALSE);
        }
    }
    update_picker(s, p);
    int over = hit_button(s, p);
    if (over != s->hover) {
        if (s->scrollTip) ShowWindow(s->scrollTip,SW_HIDE);
        if (s->scrolling) {
            TRACKMOUSEEVENT track = {sizeof(track),TME_LEAVE,s->window,0};
            TrackMouseEvent(&track);
        }
        s->hover = over;
        s->hint = false;
        KillTimer(s->window, TIMER_HINT);
        if (over >= 0) {
            SetTimer(s->window, TIMER_HINT, 400, NULL);
        }
        InvalidateRect(s->window, NULL, FALSE);
    }
}

/* WM_SETCURSOR precedes WM_MOUSEMOVE. Never let the class cursor overwrite the tool. */
static void tool_cursor(Snip *s, POINT p)
{
    int over = hit_button(s, p);
    LPCWSTR cursor = s->scrolling ? IDC_ARROW : IDC_CROSS;
    int edge = edge_at(s->area, p);
    if (palette_hit(s,p)>=0) cursor = IDC_HAND;
    else if (over >= 0 || (s->doc.selected >= 0 && PtInRect(&s->remove, p))) {
        cursor = IDC_HAND;
    } else if (s->scrolling || PtInRect(&s->bar, p)) {
        cursor = IDC_ARROW;
    } else if (edge == 1 || edge == 2) {
        cursor = IDC_SIZEWE;
    } else if (edge == 4 || edge == 8) {
        cursor = IDC_SIZENS;
    } else if (edge) {
        cursor = edge == 5 || edge == 10 ? IDC_SIZENWSE : IDC_SIZENESW;
    } else if (PtInRect(&s->area, p) && s->pen.tool == MOVE_AREA) {
        cursor = IDC_SIZEALL;
    } else if (PtInRect(&s->area, p) && s->pen.tool == TEXT_TOOL) {
        cursor = IDC_IBEAM;
    }
    SetCursor(LoadCursorW(NULL, cursor));
}

/* 滚轮按对象类型调节线宽、模糊半径或字号。 */
static void adjust_pen(Snip *s, int step)
{
    if (s->scrolling || s->drag != IDLE || s->edit) {
        return;
    }
    if (IsRectEmpty(&s->area)) {
        // 通过原生子窗口逐级选择控件，滚轮反向回到外层窗口。
        POINT screen;
        GetCursorPos(&screen);
        POINT local = {screen.x - s->origin.x, screen.y - s->origin.y};
        bool remote = false;
        RECT r = snap_at(s, local, &remote), last = r;
        s->snapParent = r;
        if (remote) {
            snip_window_at(&s->remote, local, &s->hoverArea, step, &s->hoverArea);
            return;
        }
        for (HWND w = GetTopWindow(NULL); w; w = GetWindow(w, GW_HWNDNEXT)) {
            RECT outer;
            if (w == s->window || !IsWindowVisible(w) || IsIconic(w) ||
                (GetWindowLongPtrW(w, GWL_EXSTYLE) & WS_EX_TRANSPARENT) || !GetWindowRect(w, &outer) ||
                !PtInRect(&outer, screen)) {
                continue;
            }
            for (int depth = 0; depth < 16; depth++) {
                POINT pt = screen;
                ScreenToClient(w, &pt);
                HWND child = ChildWindowFromPointEx(w, pt, CWP_SKIPINVISIBLE | CWP_SKIPTRANSPARENT);
                if (!child || child == w || !GetWindowRect(child, &outer)) {
                    break;
                }
                w = child;
                OffsetRect(&outer, -s->origin.x, -s->origin.y);
                if (!IntersectRect(&outer, &outer, &last)) {
                    break;
                }
                if (EqualRect(&outer, &last)) {
                    continue;
                }
                if (step < 0 && EqualRect(&s->hoverArea, &last)) {
                    s->hoverArea = outer;
                    return;
                }
                if (step > 0 && EqualRect(&s->hoverArea, &outer)) {
                    s->hoverArea = last;
                    return;
                }
                last = outer;
            }
            break;
        }
        return;
    }
    Document *d = &s->doc;
    int tool = d->selected >= 0 ? d->history[d->selected].pen.tool : s->pen.tool;
    if (tool == NUMBER_MARK) {
        s->pen.numberSize = limit(s->pen.numberSize + step*2, 10, 160);
    } else if (tool == TEXT_TOOL) {
        s->pen.font.lfHeight = limit(s->pen.font.lfHeight - step * 2, -160, -10);
    } else {
        s->pen.weight = limit(s->pen.weight + step, 1, 32);
    }
    if (d->selected >= 0) {
        d->draft = d->history[d->selected];
        d->draft.pen.weight = s->pen.weight;
        d->draft.pen.numberSize = s->pen.numberSize;
        d->draft.pen.font = s->pen.font;
        d->editing = true;
        commit_mark(s);
    }
}

/* 关闭时销毁 GDI 对象和全部位图，不保留任何截图像素。 */
static void free_snip(Snip *s)
{
    stitch_free(s->stitch);
    image_free(&s->desktop);
    image_free(&s->shade);
    image_free(&s->canvas);
    image_free(&s->mask);
    image_free(&s->frame);
    image_free(&s->scroll);
    image_free(&s->icons);
    image_free(&s->tint);
    if (s->valueFont) {
        DeleteObject(s->valueFont);
    }
    if (s->font) {
        DeleteObject(s->font);
    }
    if (s->editFont) {
        DeleteObject(s->editFont);
    }
    free(s);
}

/* A slider drag previews a draft and commits exactly one history entry on release. */
static void sample_palette(Snip *s, POINT p, int hit)
{
    int index = s->activeColor-COLOR_ONE;
    if (index < 0 || index >= 2) return;
    COLORREF color = palette_sample(s,p,hit);
    colorsChanged |= swatches[index] != color;
    swatches[index] = s->colors[index] = s->baseColor = s->pen.color = color;
    s->pen.gradient = false;
    Document *d = &s->doc;
    if (s->edit) {
        d->draft.pen.color = color;
        InvalidateRect(s->edit,NULL,TRUE);
    } else if (d->selected >= 0) {
        d->draft = d->history[d->selected];
        d->draft.pen.gradient = false;
        d->draft.pen.color = color;
        d->editing = true;
        s->dirty = true;
        if (!s->colorDrag) commit_mark(s);
    }
}

static bool palette_event(Snip *s, UINT msg, WPARAM wp, POINT p)
{
    if (IsRectEmpty(&s->colorPanel)) return false;
    int hit = palette_hit(s,p);
    if ((msg == WM_KEYDOWN && wp == VK_ESCAPE) || msg == WM_RBUTTONDOWN ||
        ((msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) && hit < 0)) {
        if (s->colorDrag) ReleaseCapture();
        SetRectEmpty(&s->colorPanel);
        InvalidateRect(s->window,NULL,FALSE);
        return msg == WM_KEYDOWN || msg == WM_RBUTTONDOWN;
    }
    if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
        if (hit == 1 || hit == 2) {
            s->colorDrag = hit;
            SetCapture(s->window);
        }
        if (hit > 0) sample_palette(s,p,hit);
        s->quickHover = -1;
    } else if (msg == WM_MOUSEMOVE) {
        if (s->colorDrag) sample_palette(s,p,s->colorDrag);
        else {
            int hover = hit >= 3 ? hit-3 : -1;
            if (hover == s->quickHover) return true;
            s->quickHover = hover;
        }
    } else if (msg == WM_LBUTTONUP || msg == WM_CAPTURECHANGED) {
        if (s->colorDrag) {
            if (msg == WM_LBUTTONUP) sample_palette(s,p,s->colorDrag);
            s->colorDrag = 0;
            if (!s->edit) commit_mark(s);
            if (msg == WM_LBUTTONUP) ReleaseCapture();
        }
    } else return msg == WM_MOUSEWHEEL;
    InvalidateRect(s->window,NULL,FALSE);
    return true;
}

/* 窗口非模态运行，除文本编辑框外不处理任何键盘快捷键。 */
static LRESULT CALLBACK snip_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    Snip *s = (Snip *)GetWindowLongPtrW(hwnd, GWLP_USERDATA);
    if (msg == WM_NCCREATE) {
        s = ((CREATESTRUCTW *)lp)->lpCreateParams;
        s->window = hwnd;
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, (LONG_PTR)s);
    }
    if (!s) {
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    POINT p = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
    if (palette_event(s,msg,wp,p)) return 0;
    switch (msg) {
        case WM_CTLCOLOREDIT:
            SetTextColor((HDC)wp, s->doc.draft.pen.color);
            SetBkColor((HDC)wp, s->dark ? INK : PANEL);
            SetDCBrushColor((HDC)wp, s->dark ? INK : PANEL);
            return (LRESULT)GetStockObject(DC_BRUSH);
        case WM_COMMAND:
            if (s->edit && (HWND)lp == s->edit && HIWORD(wp) == EN_CHANGE) {
                Mark *m = &s->doc.draft;
                GetWindowTextW(s->edit, m->text, 1024);
                HDC dc = GetDC(s->edit);
                HGDIOBJ old = SelectObject(dc, s->editFont);
                RECT box = {0, 0, max(48, s->area.right - s->area.left - m->a.x - 6), 0};
                DrawTextW(dc, m->text, -1, &box, DT_CALCRECT | DT_WORDBREAK | DT_NOPREFIX);
                TEXTMETRICW tm;
                GetTextMetricsW(dc, &tm);
                SelectObject(dc, old);
                ReleaseDC(s->edit, dc);
                int width = min(max(64, box.right + 10), max(48, s->area.right - s->area.left - m->a.x));
                int height = min(s->desktop.height, max(tm.tmHeight + 6, box.bottom + tm.tmHeight + 6));
                SetWindowPos(s->edit, HWND_TOP, min(s->desktop.width-width, s->area.left+m->a.x),
                             min(s->desktop.height-height, s->area.top+m->a.y), width, height,
                             SWP_NOACTIVATE);
            }
            return 0;
        case WM_SETCURSOR:
            if ((HWND)wp == hwnd && LOWORD(lp) == HTCLIENT) {
                GetCursorPos(&p);
                ScreenToClient(hwnd, &p);
                tool_cursor(s, p);
                return TRUE;
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC dc = BeginPaint(hwnd, &ps);
            HDC buffer = NULL;
            HPAINTBUFFER paint = BeginBufferedPaint(dc, &ps.rcPaint, BPBF_TOPDOWNDIB, NULL, &buffer);
            paint_window(s, paint ? buffer : dc);
            if (paint) {
                EndBufferedPaint(paint, TRUE);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_MOUSELEAVE:
            if (s->scrollTip) ShowWindow(s->scrollTip,SW_HIDE);
            s->hover=-1;
            KillTimer(hwnd,TIMER_HINT);
            break;
        case WM_MOUSEMOVE:
            mouse_move(s, p);
            return 0;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            if (s->scrollTip) ShowWindow(s->scrollTip,SW_HIDE);
            KillTimer(hwnd,TIMER_HINT);
            mouse_down(s, p, msg == WM_LBUTTONDBLCLK);
            break;
        case WM_LBUTTONUP:
            mouse_up(s, p);
            break;
        case WM_HOTKEY:
            if (s->scrolling && !s->modal && wp < TOOL_COUNT && (s->visible & (1u << wp)))
                click_tool(s,(int)wp,false);
            break;
        case WM_KEYDOWN:
            if (s->scrolling && !s->modal && !(lp & (1L << 30))) {
                if (wp == VK_RETURN) {
                    output_image(s, COPY_TOOL);
                    return 0;
                }
                if (wp == 'S' && (GetKeyState(VK_CONTROL) & 0x8000) && (s->visible & (1u << SAVE_AS))) {
                    output_image(s, SAVE_AS);
                    return 0;
                }
                if (wp == 'Z' && (GetKeyState(VK_CONTROL) & 0x8000)) {
                    click_tool(s, UNDO_TOOL, false);
                    break;
                }
            }
            if (wp != VK_ESCAPE || (lp & (1L << 30))) {
                return DefWindowProcW(hwnd, msg, wp, lp);
            }
            cancel_snip(s, VK_ESCAPE);
            break;
        case WM_RBUTTONDOWN:
        case WM_RBUTTONDBLCLK:
            cancel_snip(s, VK_RBUTTON);
            break;
        case WM_MOUSEWHEEL:
            if (s->scrolling) {
                // Some systems route the wheel to the focused toolbar instead of the window below.
                POINT screen = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
                POINT local = {screen.x - s->origin.x, screen.y - s->origin.y};
                HWND target = WindowFromPoint(screen);
                if (target && GetAncestor(target, GA_ROOT) != hwnd && PtInRect(&s->area, local))
                    PostMessageW(target, WM_MOUSEWHEEL, wp, lp);
                return 0;
            }
            adjust_pen(s, GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 1 : -1);
            break;
        case WM_CAPTURECHANGED:
            if (s->drag != IDLE) {
                s->drag = IDLE;
                s->doc.editing = false;
                s->dirty = true;
            }
            break;
        case WM_TIMER:
            if (s->modal) {
                return 0;
            }
            if (wp == TIMER_SCROLL) {
                scroll_tick(s);
                return 0;
            }
            KillTimer(hwnd, wp);
            if (wp == TIMER_HINT) {
                s->hint = true;
                scroll_tip(s);
            }
            if (wp == TIMER_CANCEL) {
                s->armed = false;
            }
            break;
        case WM_CLOSE:
        case WM_DISPLAYCHANGE:
            if (!s->modal) {
                DestroyWindow(hwnd);
            }
            return 0;
        case WM_DESTROY:
            if (s->scrolling) scroll_keys(hwnd,false);
            // 全屏远程控制时截图结束后把焦点还给远程画面窗口，键鼠无需再点一下。
            if (s->prevForeground && IsWindow(s->prevForeground) && IsWindowVisible(s->prevForeground) &&
                GetForegroundWindow() == hwnd)
                SetForegroundWindow(s->prevForeground);
            return 0;
        case WM_NCDESTROY:
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
            if (g_snip == s) {
                g_snip = NULL;
                free_snip(s);
                BufferedPaintUnInit();
            }
            return DefWindowProcW(hwnd, msg, wp, lp);
        default:
            return DefWindowProcW(hwnd, msg, wp, lp);
    }
    InvalidateRect(hwnd, NULL, FALSE);
    return 0;
}

/* 界面线程退出时显式回收非模态覆盖层。 */
void snip_close(void)
{
    if (g_snip) {
        SendMessageW(g_snip->window, WM_CLOSE, 0, 0);
    }
}

/* 在覆盖层显示之前冻结整个虚拟桌面，底图与遮罩互相独立。 */
BOOL snip_capture_desktop(HDC target, POINT origin, int w, int h)
{
    HDC dc = GetDC(NULL);
    if (!dc) {
        return FALSE;
    }
    BOOL ok = BitBlt(target, 0, 0, w, h, dc, origin.x, origin.y, SRCCOPY | CAPTUREBLT);
    if (!ok) {
        // 部分远程或虚拟显示驱动不支持 CAPTUREBLT，回退为普通桌面复制。
        ok = BitBlt(target, 0, 0, w, h, dc, origin.x, origin.y, SRCCOPY);
    }
    ReleaseDC(NULL, dc);
    return ok;
}

static DWORD freeze_screen(Snip *s, SnipCapture capture)
{
    int w = GetSystemMetrics(SM_CXVIRTUALSCREEN), h = GetSystemMetrics(SM_CYVIRTUALSCREEN);
    s->origin = (POINT){GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN)};
    if (image_create(&s->desktop, w, h) || image_create(&s->shade, w, h)) {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    if (!capture(s->desktop.dc, s->origin, w, h)) {
        return ERROR_READ_FAULT;
    }
    GdiFlush();
    for (int i = 0; i < w * h; i++) {
        s->shade.data[i] = (s->desktop.data[i] & 0xfefefe) >> 1;
    }
    return ERROR_SUCCESS;
}

/* 单实例覆盖层，重复按截图键不重复分配桌面缓冲。 */
DWORD snip_start(uint32_t visible, BOOL picker, SnipRenderer render, HWND remote, RECT viewport, SnipCapture capture)
{
    if (g_snip) {
        return ERROR_SUCCESS;
    }
    WNDCLASSW wc = {0};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = snip_proc;
    wc.hInstance = GetModuleHandleW(NULL);
    wc.lpszClassName = L"MyRDP.NativeSnip";
    wc.hCursor = NULL;
    if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return GetLastError();
    }
    Snip *s = calloc(1, sizeof(*s));
    if (!s) {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    DWORD error = freeze_screen(s, capture);
    if (error) {
        free_snip(s);
        return error;
    }
    if (remote) {
        OffsetRect(&viewport, -s->origin.x, -s->origin.y);
        s->remote.root = remote;
        snip_detect_windows(&s->remote, &s->desktop, viewport);
    }
    s->visible = visible | (1u << CANCEL_TOOL);
    s->picker = picker != FALSE;
    s->hover = -1;
    s->doc.selected = -1;
    s->dirty = true;
    memcpy(s->colors,swatches,sizeof(swatches));
    s->baseColor = s->colors[0];
    s->pen.color = s->baseColor;
    s->activeColor = COLOR_ONE;
    s->pen.weight = 3;
    s->pen.numberSize = 20;
    s->pen.font.lfHeight = -24;
    s->pen.font.lfQuality = ANTIALIASED_QUALITY;
    s->pen.font.lfCharSet = DEFAULT_CHARSET;
    wcscpy(s->pen.font.lfFaceName, L"Microsoft YaHei UI");
    POINT p;
    GetCursorPos(&p);
    p.x -= s->origin.x;
    p.y -= s->origin.y;
    s->monitor = monitor_at(s, p);
    s->snapParent = s->hoverArea = snap_window(s, p);
    /* Keep the capture above our own topmost fullscreen session, without owning external windows. */
    HWND owner = GetForegroundWindow();
    s->prevForeground = owner;
    if (GetWindowThreadProcessId(owner,NULL) != GetCurrentThreadId()) owner = NULL;
    HWND hwnd =
        CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName, L"MyRDP 截图", WS_POPUP | WS_CLIPCHILDREN,
                        s->origin.x, s->origin.y, s->desktop.width, s->desktop.height, owner, NULL, wc.hInstance, s);
    if (!hwnd) {
        free_snip(s);
        return ERROR_INVALID_WINDOW_HANDLE;
    }
    g_snip = s;
    BufferedPaintInit();
    s->dpi = (int)GetDpiForWindow(hwnd);
    s->cell = MulDiv(26, s->dpi, 96);
    DWORD light = 1, bytes = sizeof(light);
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"AppsUseLightTheme", RRF_RT_REG_DWORD, NULL, &light, &bytes);
    s->dark = !light;
    int iconSize = MulDiv(24, s->dpi, 96);
    if (!render || image_create(&s->icons, TOOL_COUNT * iconSize, iconSize) ||
        image_create(&s->tint, iconSize, iconSize) || !render(s->icons.data, iconSize)) {
        // A failed toolbar render must not discard the captured desktop.
        image_free(&s->icons);
        image_free(&s->tint);
    }
    s->font = CreateFontW(-MulDiv(14, s->dpi, 96), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                          ANTIALIASED_QUALITY, 0, L"Microsoft YaHei UI");
    s->valueFont = CreateFontW(-MulDiv(20, s->dpi, 96), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                               ANTIALIASED_QUALITY, 0, L"Consolas");
    update_picker(s, p);
    if (GetCapture()) ReleaseCapture();
    SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_SHOWWINDOW | SWP_NOMOVE | SWP_NOSIZE);
    tool_cursor(s, p);
    SetForegroundWindow(hwnd);
    SetFocus(hwnd);
    UpdateWindow(hwnd);
    return ERROR_SUCCESS;
}
