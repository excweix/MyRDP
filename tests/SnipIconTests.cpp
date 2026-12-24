#include <windows.h>
#include <objbase.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <vector>

#include "ExDUIR_Func.h"
#include "ExDUIR_Struct.h"
#include "snip.h"

static LRESULT CALLBACK ProbeProc(HWND, HEXDUI, INT, WPARAM, LPARAM, LRESULT*) { return 0; }

// 截图工具栏图标由 ExDUIR 的 SVG 渲染器光栅化；currentColor 填充与负原点 viewBox
// （Material Symbols 的 0 -960 960 960）都曾被解析器拒绝或画到画布外，导致工具栏只剩文字占位。
int main() {
    if (FAILED(OleInitialize(nullptr))) return 77;
    std::vector<char> theme(Default_ext, Default_ext + Default_ext_size);
    if (!Ex_Init(GetModuleHandleW(nullptr), ENGINE_FLAG_DPI_ENABLE, 0, 0, theme.data(), theme.size(),
                 L"Microsoft YaHei UI", 13)) {
        std::fprintf(stderr, "Ex_Init failed\n");
        return 1;
    }
    HWND window = Ex_WndCreate(0, L"Ex_DirectUI", L"MyRDP snip icon test", 0, 0, 320, 200, 0, 0);
    if (!window) {
        std::fprintf(stderr, "Ex_WndCreate failed\n");
        Ex_UnInit();
        return 1;
    }
    HEXDUI dui = Ex_DUIBindWindowEx(
        window, 0, WINDOW_STYLE_MAINWINDOW | WINDOW_STYLE_NOSHADOW | WINDOW_STYLE_DIRECT_BACKGROUND, 0, ProbeProc);
    static constexpr struct {
        SnipTool tool;
        const char* svg;
    } icons[] = {
#include "SnipVectors.inc"
    };
    constexpr int size = 24;
    constexpr int width = TOOL_COUNT * size;
    int status = 1;
    HEXCANVAS canvas = dui ? _canvas_createfromexdui(dui, width, size, 0) : 0;
    if (!canvas) {
        std::fprintf(stderr, "canvas creation failed\n");
    } else if (!_canvas_begindraw(canvas) || !_canvas_clear(canvas, 0)) {
        std::fprintf(stderr, "canvas begin failed\n");
    } else {
        bool created = true;
        for (const auto& icon : icons) {
            HEXSVG svg = 0;
            if (!_svg_create(icon.svg, &svg) || !svg) {
                std::fprintf(stderr, "SVG parse failed for tool %d\n", static_cast<int>(icon.tool));
                created = false;
                break;
            }
            if (!_canvas_drawsvg(canvas, svg, static_cast<float>(size * icon.tool), 0, static_cast<float>(size),
                                 static_cast<float>(size))) {
                std::fprintf(stderr, "SVG draw failed for tool %d\n", static_cast<int>(icon.tool));
                created = false;
            }
            _svg_destroy(svg);
        }
        _canvas_enddraw(canvas);
        HEXIMAGE image = 0;
        EX_BITMAPDATA data{};
        if (!created || !_img_createfromcanvas(canvas, &image) || !_img_lock(image, nullptr, 1, 0, &data)) {
            std::fprintf(stderr, "canvas readback failed\n");
        } else {
            status = 0;
            for (int tool = 0; tool < TOOL_COUNT; ++tool) {
                int opaque = 0;
                for (int y = 0; y < size; ++y) {
                    const auto* row = static_cast<const BYTE*>(data.scan0) + y * data.stride + tool * size * 4;
                    for (int x = 0; x < size; ++x) opaque += row[x * 4 + 3] > 32;
                }
                if (opaque < 20) {
                    std::fprintf(stderr, "tool %d rendered %d pixels\n", tool, opaque);
                    status = 2;
                }
            }
            _img_unlock(image, &data);
        }
        if (image) _img_destroy(image);
        _canvas_destroy(canvas);
    }
    DestroyWindow(window);
    Ex_UnInit();
    OleUninitialize();
    return status;
}
