#include "Screenshot.h"
#include "SnipWindows.h"
#include "snip_ui.h"
#include <algorithm>
#include <cstring>
#include <cstdio>
#include <vector>
#include <thread>

// The private desktop never becomes the input desktop. Exercise the real
// overlay's mouse routing, selection and toolbar without sending global input.
static int CheckOverlay() {
    HDESK desktop = CreateDesktopW(L"MyRDP.SnipOverlayTest", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desktop) return 77;
    int status = 77;
    std::thread worker([&] {
        if (!SetThreadDesktop(desktop)) return;
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        HWND frame = CreateWindowExW(WS_EX_TOPMOST, L"STATIC", nullptr, WS_POPUP | WS_VISIBLE,
                                     0, 0, 640, 480, nullptr, nullptr, nullptr, nullptr);
        if (!frame) { status = 32; return; }
        const RECT view{0,0,640,480};
        auto render = [](uint32_t*, int) -> BOOL { return TRUE; };
        status = 33;
        // An inactive desktop has no readable screen DC. Paint the source
        // into the same bitmap passed to the real desktop capture function.
        auto capture = [](HDC dc, POINT origin, int w, int h) -> BOOL {
            RECT r{80,60,560,340};
            OffsetRect(&r, -origin.x, -origin.y);
            return PatBlt(dc, 0, 0, w, h, BLACKNESS) &&
                   FillRect(dc, &r, (HBRUSH)GetStockObject(WHITE_BRUSH));
        };
        auto failedIcons = [](uint32_t*, int) -> BOOL { return FALSE; };
        if (snip_start(UINT32_MAX, FALSE, failedIcons, frame, view, capture)) {
            status = 36;
            DestroyWindow(frame);
            return;
        }
        snip_close();
        const auto error = snip_start(UINT32_MAX, FALSE, render, frame, view, capture);
        if (error) std::fprintf(stderr,"Overlay startup error %lu\n",error);
        if (!error) {
            HWND overlay = FindWindowW(L"MyRDP.NativeSnip", nullptr);
            auto* s = reinterpret_cast<Snip*>(GetWindowLongPtrW(overlay, GWLP_USERDATA));
            if (!s || s->remote.root != frame) std::fprintf(stderr, "Missing overlay or frame binding\n");
            if (s && s->remote.root == frame) {
                RECT r{80,60,560,340};
                OffsetRect(&r, -s->origin.x, -s->origin.y);
                LPARAM point = MAKELPARAM(r.left+60, r.top+60);
                SendMessageW(overlay, WM_MOUSEMOVE, 0, point);
                status = 34;
                if (EqualRect(&s->hoverArea, &r)) {
                    SendMessageW(overlay, WM_LBUTTONDOWN, MK_LBUTTON, point);
                    SendMessageW(overlay, WM_LBUTTONUP, 0, point);
                    status = EqualRect(&s->area, &r) && !IsRectEmpty(&s->items[LONG_SHOT]) ? 0 : 35;
                }
            }
            snip_close();
        }
        DestroyWindow(frame);
    });
    worker.join();
    CloseDesktop(desktop);
    return status;
}

static int CheckWindowCapture() {
    // Frozen local desktop, with a remote viewport on the second monitor.
    std::vector<uint32_t> pixels(1600 * 800, 0x20324a);
    Image image{};
    image.data = pixels.data();
    image.width = 1600;
    image.height = 800;
    const RECT view{800, 60, 1580, 750};
    auto fill = [&](RECT r, uint32_t color) {
        for (int y = r.top; y < r.bottom; ++y)
            std::fill_n(pixels.data() + y * image.width + r.left, r.right - r.left, color);
    };
    SnipWindows map{};
    auto scan = [&] { snip_detect_windows(&map, &image, view); };
    const RECT outer{844,105,1410,680}, child{925,210,1180,390};
    const POINT p{1000,265};
    RECT hit{};
    fill({100,120,720,650}, 0xdddddd);
    scan();
    if (map.count || snip_window_at(&map, p, nullptr, 0, &hit)) return 20;
    fill(outer, 0xfcfcfc);
    fill({844,105,1410,152}, 0xb1cdec);
    fill(child, 0x242424);
    scan();
    if (!snip_window_at(&map, p, nullptr, 0, &hit) || !EqualRect(&hit, &outer)) return 21;
    if (!snip_window_at(&map, p, &hit, -1, &hit) || !EqualRect(&hit, &child)) return 22;
    if (snip_window_at(&map, p, &hit, -1, &hit)) return 23;
    if (!snip_window_at(&map, p, &hit, 1, &hit) || !EqualRect(&hit, &outer)) return 24;
    if (snip_window_at(&map, {240,260}, nullptr, 0, &hit)) return 25;
    // Only the front window still has four continuous edges.
    const RECT front{1080,255,1490,540};
    fill(front, 0x875689);
    scan();
    if (!snip_window_at(&map, {1280,405}, nullptr, 0, &hit) || !EqualRect(&hit, &front)) return 26;
    fill(view, 0x323232);
    const RECT clipped{800,186,1405,672};
    fill(clipped, 0x505050);
    scan();
    if (!snip_window_at(&map, p, nullptr, 0, &hit) || !EqualRect(&hit, &clipped)) return 27;
    // Rounded corners and sparse compression gaps must not break the sides.
    fill(view, 0x202020);
    fill({852,105,1402,680}, 0x424242);
    fill({844,113,1410,672}, 0x424242);
    for (int x = 880; x < 1380; x += 75) fill({x,105,x+2,106}, 0x202020);
    scan();
    if (!snip_window_at(&map, p, nullptr, 0, &hit) || !EqualRect(&hit, &outer)) return 28;
    fill(view, 0x252525);
    RECT left{800,60,1190,702}, right{1190,60,1580,702};
    fill(left, 0xe1e1e1);
    fill(right, 0xaaaaaa);
    scan();
    if (!snip_window_at(&map, p, nullptr, 0, &hit) || !EqualRect(&hit, &left)) return 29;
    if (!snip_window_at(&map, {1400,300}, nullptr, 0, &hit) || !EqualRect(&hit, &right)) return 30;
    fill(right, 0xe1e1e1);
    scan();
    const RECT maximized{800,60,1580,702};
    if (!snip_window_at(&map, p, nullptr, 0, &hit) || !EqualRect(&hit, &maximized)) return 31;
    return 0;
}

int main(int argc, char** argv) {
    if (argc == 2 && !std::strcmp(argv[1], "overlay")) return CheckOverlay();
    if (argc == 2 && !std::strcmp(argv[1], "windows")) return CheckWindowCapture();
    using namespace remote::screenshot;
    if (!buttons[LONG_SHOT].visible) return 19;
    LoadHidden(L"tool.highlight tool.watermark color.2 file.quicksave");
    if (!picker || enabled || Hidden() != L"color.2") return 1;
    LoadHidden(L"");
    for (auto& button : buttons) {
        button.visible = false;
        const auto keys = Hidden();
        if (keys != button.key) return 2;
        LoadHidden(L"");
        if (!button.visible) return 3;
        LoadHidden(keys + L" unknown");
        if (button.visible || Hidden() != keys) return 4;
        button.visible = true;
    }
    LoadHidden(L"file.save tool.line tool.rectX edit.line");
    if (Hidden() != L"tool.line edit.line file.save") return 5;
    LoadHidden(L"");
    int offset = 0;
    for (const auto& group : groups) {
        if (offset != group.start) return 6;
        offset = group.end;
        ToggleGroup(group);
        if (VisibleCount(group)) return 7;
        ToggleGroup(group);
        if (!Hidden().empty()) return 8;
        buttons[group.start].visible = false;
        ToggleGroup(group);
        if (!Hidden().empty()) return 9;
    }
    if (offset != std::size(buttons)) return 10;
    if (Valid('A',0) || !Valid('A',MOD_CONTROL|MOD_ALT) || !Valid(VK_F1,0) || Valid(0,0)) return 11;
    // Use temporary message-only windows so no physical keystroke is injected.
    HWND receiver = CreateWindowExW(0, L"STATIC", nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    HWND other = CreateWindowExW(0, L"STATIC", nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    if (!receiver || !other) return 12;
    const UINT mods = MOD_CONTROL | MOD_SHIFT | MOD_ALT;
    if (!RegisterHotKey(other, 1, mods, VK_F24)) return 13;
    Record(receiver, true);
    if (!Assign(receiver, VK_F23, mods) || enabled) return 14;
    Enable(receiver, true);
    if (!enabled || RegisterHotKey(other, 2, mods, VK_F23)) return 15;
    Record(receiver, true);
    if (Assign(receiver, VK_F24, mods) || !enabled || key != VK_F23 || recording) return 16;
    if (RegisterHotKey(other, 2, mods, VK_F23)) return 17;
    Enable(receiver, false);
    if (!RegisterHotKey(other, 2, mods, VK_F23)) return 18;
    UnregisterHotKey(other, 1);
    UnregisterHotKey(other, 2);
    DestroyWindow(other);
    DestroyWindow(receiver);
}
