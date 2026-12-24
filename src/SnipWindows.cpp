#ifndef NOMINMAX
#define NOMINMAX
#endif
#include "SnipWindows.h"
#include <algorithm>
#include <cstdlib>
#include <memory>
#include <new>

namespace {
// Only scan the frozen image once. Keep the longest runs on a busy desktop
// so text, video noise and table grids cannot grow the search unboundedly.
struct Line {
    int pos, start, end;
    int length() const { return end - start; }
};

struct Lines {
    Line data[384];
    int count = 0;
    static bool longer(Line a, Line b) { return a.length() > b.length(); }
    void add(Line line) {
        if (count == 384) {
            if (line.length() <= data[0].length()) return;
            std::pop_heap(data, data + count--, longer);
        }
        data[count++] = line;
        std::push_heap(data, data + count, longer);
    }
    void sort() {
        std::sort(data, data + count, [](Line a, Line b) { return a.pos < b.pos; });
    }
};

struct Run {
    int start = 0, end = 0, hits = 0;
    void flush(Lines& lines, int pos) {
        if (end - start >= 36 && hits * 5 >= (end - start) * 4)
            lines.add({pos, start, end});
        hits = 0;
    }
    void hit(Lines& lines, int pos, int at) {
        if (hits && at - end > 4) flush(lines, pos);
        if (!hits) start = at;
        end = at + 1;
        ++hits;
    }
};

bool edge(uint32_t a, uint32_t b) {
    if (a == b) return false;
    return std::abs(int(a & 255) - int(b & 255)) >= 14 ||
           std::abs(int((a >> 8) & 255) - int((b >> 8) & 255)) >= 14 ||
           std::abs(int((a >> 16) & 255) - int((b >> 16) & 255)) >= 14;
}

long long area(RECT r) {
    return static_cast<long long>(r.right - r.left) * (r.bottom - r.top);
}

// Rounded corners can shorten either run. Match their endpoints to
// perpendicular sides rather than assuming a specific Windows theme.
constexpr int corner = 14;
int side(const Lines& lines, int expected, int from, int to, int boundary) {
    if (std::abs(expected - boundary) <= 2) return boundary;
    const auto end = lines.data + lines.count;
    auto it = std::lower_bound(lines.data, end, expected - corner, [](Line l, int p) { return l.pos < p; });
    int best = -1, error = 1000;
    for (; it != end && it->pos <= expected + corner; ++it) {
        int a = std::abs(it->start - from), b = std::abs(it->end - to);
        if (a > corner || b > corner) continue;
        const int score = a + b + std::abs(it->pos - expected);
        if (score < error) { best = it->pos; error = score; }
    }
    return best;
}

void addBox(SnipWindows& map, RECT box) {
    if (box.right - box.left < 72 || box.bottom - box.top < 40 || EqualRect(&box, &map.viewport)) return;
    for (unsigned i = 0; i < map.count; ++i) {
        RECT& r = map.boxes[i];
        if (std::abs(r.left - box.left) <= 3 && std::abs(r.right - box.right) <= 3 &&
            std::abs(r.top - box.top) <= 3 && std::abs(r.bottom - box.bottom) <= 3) {
            if (area(box) > area(r)) r = box;
            return;
        }
    }
    if (map.count < SNIP_MAX_BOXES) map.boxes[map.count++] = box;
}

void rectangles(SnipWindows& map, const Lines& parallel, const Lines& cross, bool vertical) {
    const RECT& v = map.viewport;
    const int start = vertical ? v.top : v.left, end = vertical ? v.bottom : v.right;
    const int low = vertical ? v.left : v.top, high = vertical ? v.right : v.bottom;
    auto emit = [&](int a, int b, int c, int d) {
        addBox(map, vertical ? RECT{a,c,b,d} : RECT{c,a,d,b});
    };
    for (int i = 0; i < parallel.count; ++i) {
        const Line a = parallel.data[i];
        for (int j = i + 1; j < parallel.count; ++j) {
            const Line b = parallel.data[j];
            if (b.pos - a.pos < 40 || std::abs(a.start - b.start) > corner ||
                std::abs(a.end - b.end) > corner) continue;
            const int left = std::min(a.start, b.start), right = std::max(a.end, b.end);
            int x = side(cross, left, a.pos, b.pos, start);
            int y = side(cross, right, a.pos, b.pos, end);
            // A pair of full-width toolbar dividers alone is not a window.
            if ((x < 0 || x == start) && (y < 0 || y == end)) continue;
            // A missing side often belongs to a window occluded by another.
            if (x >= 0 && y >= 0) emit(a.pos, b.pos, x, y);
        }
        // A window clipped by the viewport has no pixel transition at that edge.
        for (int border : {low, high}) {
            int from = std::min(border, a.pos), to = std::max(border, a.pos);
            if (to - from < 40) continue;
            const int x = side(cross, a.start, from, to, start);
            const int y = side(cross, a.end, from, to, end);
            if (x >= 0 && y >= 0 && (x != start || y != end)) emit(from, to, x, y);
        }
    }
}

// A tiled desktop can have just one visible boundary. Only accept full-height
// separators and allow for a bottom taskbar. Keep closed windows above tiles.
void tiles(SnipWindows& map, const Lines& rows, const Lines& cols) {
    const RECT v = map.viewport;
    int bottom = v.bottom;
    for (int i = 0; i < rows.count; ++i) {
        const auto& row = rows.data[i];
        const int h = v.bottom - row.pos;
        if (h >= 28 && h <= 100 && row.start <= v.left + 2 && row.end >= v.right - 2)
            bottom = row.pos;
    }
    int left = v.left;
    for (int i = 0; i < cols.count; ++i) {
        const auto& col = cols.data[i];
        if (col.start > v.top + 2 || std::abs(col.end - bottom) > 2 ||
            col.pos - left < 160 || v.right - col.pos < 160) continue;
        addBox(map, {left, v.top, col.pos, bottom});
        left = col.pos;
    }
    addBox(map, {left, v.top, v.right, bottom});
    if (bottom < v.bottom && map.count < SNIP_MAX_BOXES)
        map.boxes[map.count++] = {v.left, bottom, v.right, v.bottom};
}
}

void snip_detect_windows(SnipWindows* map, const Image* image, RECT viewport) {
    map->count = 0;
    RECT desktop{0, 0, image->width, image->height};
    if (!IntersectRect(&map->viewport, &viewport, &desktop) || !image->data) return;
    const auto& v = map->viewport;
    std::unique_ptr<Run[]> columns(new(std::nothrow) Run[v.right - v.left]);
    if (!columns) return;
    Lines rows, cols;
    for (int y = v.top; y < v.bottom; ++y) {
        Run row;
        const auto* pixels = image->data + size_t(y) * image->width;
        for (int x = v.left; x < v.right; ++x) {
            if (x > v.left && edge(pixels[x], pixels[x - 1])) columns[x - v.left].hit(cols, x, y);
            if (y > v.top && edge(pixels[x], pixels[x - image->width])) row.hit(rows, y, x);
        }
        row.flush(rows, y);
    }
    for (int x = v.left + 1; x < v.right; ++x) columns[x - v.left].flush(cols, x);
    rows.sort();
    cols.sort();
    rectangles(*map, rows, cols, false);
    rectangles(*map, cols, rows, true);
    std::sort(map->boxes, map->boxes + map->count, [](RECT a, RECT b) { return area(a) > area(b); });
    tiles(*map, rows, cols);
}

BOOL snip_window_at(const SnipWindows* map, POINT p, const RECT* current, int step, RECT* result) {
    if (!PtInRect(&map->viewport, p)) return FALSE;
    // Default to the outer window. The wheel walks nested rectangles only.
    const RECT* next = nullptr;
    for (unsigned i = 0; i < map->count; ++i) {
        const RECT& box = map->boxes[i];
        if (!PtInRect(&box, p)) continue;
        if (current && step) {
            RECT overlap;
            if (EqualRect(current, &box) || !IntersectRect(&overlap, current, &box) ||
                !EqualRect(&overlap, step < 0 ? &box : current)) continue;
            if (!next || (step < 0 ? area(box) > area(*next) : area(box) < area(*next))) next = &box;
            continue;
        }
        *result = box;
        return TRUE;
    }
    if (next) *result = *next;
    return next != nullptr;
}
