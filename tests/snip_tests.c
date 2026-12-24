/* 2026-12-22 Codex: 使用合成像素验证截图，与当前屏幕和系统剪贴板隔离。 */
#define COBJMACROS
#include "snip_draw.h"
#include <wincodec.h>
#include <stdio.h>
#include <ole2.h>
#include <wchar.h>
#define CHECK(expr)                                                                                                    \
    do {                                                                                                               \
        if (!(expr)) {                                                                                                 \
            fprintf(stderr, "line %d: %s\n", __LINE__, #expr);                                                         \
            return 1;                                                                                                  \
        }                                                                                                              \
    } while (0)

/* 含重复区域的连续两帧只应追加新出现的行。 */
static int test_stitch(void)
{
    Image a = {0}, b = {0};
    Stitch *state = NULL;
    CHECK(image_create(&a, -1, 1) != 0);
    CHECK(image_create(&a, 32767, 32767) != 0);
    CHECK(!image_create(&a, 64, 96) && !image_create(&b, 64, 96));
    for (int i = 0; i < 64 * 96; i++) {
        a.data[i] = i;
        b.data[i] = i + 64 * 32;
    }
    CHECK(stitch_push(&state, &a, &b) == ERROR_SUCCESS);
    CHECK(a.height == 128 && a.width == 64);
    for (int i = 0; i < 64 * 128; i++) {
        CHECK(a.data[i] == (uint32_t)i);
    }
    CHECK(stitch_push(&state, &a, &b) == ERROR_NO_MORE_ITEMS && a.height == 128);
    memset(b.data, 0xff, 64 * 96 * 4);
    CHECK(stitch_push(&state, &a, &b) == ERROR_INVALID_DATA && a.height == 128);
    stitch_free(state);
    state = NULL;
    image_free(&a);
    CHECK(!image_create(&a, 64, 96));
    for (int y = 0; y < 96; y++) {
        for (int x = 0; x < 64; x++) {
            a.data[y * 64 + x] = y + 1;
            b.data[y * 64 + x] = y < 12 || y >= 84 ? y + 1 : y + 21;
        }
    }
    CHECK(stitch_push(&state, &a, &b) == ERROR_SUCCESS && a.height == 116);
    CHECK(a.data[103 * 64] == 104 && a.data[104 * 64] == 85 && a.data[115 * 64] == 96);
    stitch_free(state);
    state = NULL;
    image_free(&a);
    /* Fixed rows survive a second scroll and undo, despite scrollbar and RGB noise. */
    CHECK(!image_create(&a, 64, 96));
    for (int frame = 0; frame <= 2; frame++) {
        for (int y = 0; y < 96; y++) {
            for (int x = 0; x < 64; x++) {
                int row = y < 12 || y >= 84 ? y : y + frame*20;
                uint32_t value = (row*0x010931u+x*0x112233u) & 0xffffffu;
                if (x == 63) value += frame*33;
                /* Two of eight segments change independently of scrolling. */
                if (frame && x<16 && y >= 12 && y < 84) value ^= 0x010101;
                (frame ? b.data : a.data)[64*y+x] = value;
            }
        }
        if (frame) {
            CHECK(stitch_push(&state,&a,&b)==ERROR_SUCCESS);
            CHECK(a.height == 96+20*frame && a.data[(a.height-12)*64] == 84*0x010931u);
        }
    }
    CHECK(stitch_undo(state,&a));
    CHECK(a.height == 116 && a.data[104*64] == 84*0x010931u);
    stitch_free(state);
    state = NULL;
    image_free(&a);
    CHECK(!image_create(&a, 64, 96));
    for (int y=0;y<96;++y) for (int x=0;x<64;++x) {
        int row = y<12 || y>=84 ? y : y+17;
        a.data[y*64+x] = (x<12 ? 20+(y*47%197) : 240)*0x010101u;
        b.data[y*64+x] = (x<12 ? 20+(row*47%197) : 240)*0x010101u + 0x020104u;
    }
    CHECK(stitch_push(&state,&a,&b)==ERROR_SUCCESS && a.height==113);
    CHECK(stitch_push(&state,&a,&b)==ERROR_NO_MORE_ITEMS);
    stitch_free(state);
    image_free(&a);
    image_free(&b);
    return 0;
}

/* Expected dimensions and byte sums from AirSnip 1.2.2 Canvas::push/to_pixmap.
 * Fixed header 10, footer 12, sticky sidebar 12. Failed frames must not advance prev. */
static int test_longshot(void)
{
    Image out = {0}, frame = {0};
    Stitch *state = NULL;
    CHECK(!image_create(&out,128,96) && !image_create(&frame,128,96));
    const int offsets[] = {100,120,143,400,163,146,122,122};
    const int heights[] = {96,116,139,139,159,176,200,200,176};
    const int sums[] = {4645124,5883169,7330993,7330993,8340363,9270807,10565793,10565793,9270807};
    for (int i=0;i<=8;i++) {
        if (i==8) {
            CHECK(stitch_undo(state,&out));
        } else {
            for (int y=0;y<96;y++) for (int x=0;x<128;x++) {
                int r = y<10 || y>=84 || x<12 ? y : y+offsets[i];
                frame.data[128*y+x]=(r*70991+x*13)&0xffffff;
            }
            if (!i) memcpy(out.data,frame.data,128*96*4);
            DWORD status=stitch_push(&state,&out,&frame);
            CHECK(status == (i==3 ? ERROR_INVALID_DATA : i==0 || i==7 ? ERROR_NO_MORE_ITEMS : ERROR_SUCCESS));
        }
        CHECK(out.height==heights[i]);
        int sum=0;
        for (int j=0;j<128*out.height*4;j++) sum+=((unsigned char *)out.data)[j];
        CHECK(sum==sums[i]);
    }
    stitch_free(state);
    image_free(&out);
    image_free(&frame);
    return 0;
}

static int test_badge(void)
{
    Image canvas={0}, mask={0};
    CHECK(!image_create(&canvas,128,96) && !image_create(&mask,128,96));
    Document *doc=calloc(1,sizeof(*doc));
    CHECK(doc);
    doc->count=1;
    Mark *m=&doc->history[0];
    m->a=m->b=(POINT){64,48};
    m->pen.tool=NUMBER_MARK;
    m->pen.numberSize=20;
    m->pen.weight=3;
    wcscpy(m->text,L"1");
    measure_badge(m,canvas.dc);
    CHECK(m->badgeRadius==16);
    wcscpy(m->text,L"123");
    measure_badge(m,canvas.dc);
    CHECK(m->badgeRadius>16);
    for (int light=0;light<2;light++) {
        m->pen.color=light ? RGB(255,255,255) : RGB(0,0,0);
        draw_marks(doc,&canvas,&mask);
        GdiFlush();
        int ink=0;
        for (int y=40;y<57;y++) for (int x=50;x<78;x++) {
            int value=canvas.data[y*128+x]&255;
            ink+=light ? value<60 : value>195;
        }
        CHECK(ink>35);
    }
    free(doc);
    image_free(&canvas);
    image_free(&mask);
    return 0;
}

/* 验证所有工具可绘制、编辑覆盖、撤销与选区外裁剪。 */
static int test_render(void)
{
    Image canvas = {0}, mask = {0};
    CHECK(!image_create(&canvas, 128, 128) && !image_create(&mask, 128, 128));
    Document *doc = calloc(1, sizeof(*doc));
    CHECK(doc);
    doc->count = 1;
    Mark *m = &doc->history[0];
    m->a = (POINT){20, 20};
    m->b = (POINT){80, 80};
    m->pen.filled = true;
    m->pen.color = RGB(255, 0, 0);
    m->pen.weight = 3;
    m->id = 1;
    m->curve[0] = (POINT){30, 40};
    m->curve[1] = (POINT){60, 65};
    m->path[0] = m->a;
    m->path[1] = m->b;
    m->points = 2;
    wcscpy(m->text, L"Ab");
    m->pen.font.lfHeight = -16;
    for (int tool = BOX; tool <= PENCIL; tool++) {
        m->pen.tool = tool;
        GdiFlush();
        for (int i = 0; i < 128 * 128; i++) {
            canvas.data[i] = (i % 2) ? 0xffffff : 0x303030;
        }
        draw_marks(doc, &canvas, &mask);
        GdiFlush();
        int changed = 0;
        for (int i = 0; i < 128 * 128; i++) {
            changed += canvas.data[i] != ((i % 2) ? 0xffffffu : 0x303030u);
        }
        CHECK(changed > 0);
        if (tool == BOX) {
            CHECK(canvas.data[50 * 128 + 50] == 0xff0000);
        }
        if (tool == SPOTLIGHT) {
            CHECK(canvas.data[50 * 128 + 50] == 0x303030 && canvas.data[0] == 0x181818);
        }
    }
    doc->history[1] = *m;
    doc->history[1].deleted = true;
    doc->count = 2;
    CHECK(!mark_current(doc, 0) && !mark_current(doc, 1));
    doc->count = 1;
    CHECK(mark_current(doc, 0));
    mark_move(m, -66, -54);
    draw_marks(doc, &canvas, &mask);
    free(doc);
    image_free(&canvas);
    image_free(&mask);
    return 0;
}

/* 解码首帧，限制图片大小，避免任意尺寸文件耗尽截图内存。 */
static HRESULT image_load(Image *image, const wchar_t *path)
{
    if (!image || image->data || !path) {
        return E_INVALIDARG;
    }
    IWICImagingFactory *factory = NULL;
    IWICBitmapDecoder *decoder = NULL;
    IWICBitmapFrameDecode *frame = NULL;
    IWICFormatConverter *converter = NULL;
    UINT w = 0, h = 0;
    HRESULT hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
                                  (void **)&factory);
    if (SUCCEEDED(hr)) {
        hr = IWICImagingFactory_CreateDecoderFromFilename(factory, path, NULL, GENERIC_READ,
                                                          WICDecodeMetadataCacheOnDemand, &decoder);
    }
    if (SUCCEEDED(hr)) {
        hr = IWICBitmapDecoder_GetFrame(decoder, 0, &frame);
    }
    if (SUCCEEDED(hr)) {
        hr = IWICBitmapFrameDecode_GetSize(frame, &w, &h);
    }
    if (SUCCEEDED(hr) && (!w || !h || w > 4096 || h > 4096 || w * h > 4194304)) {
        hr = E_INVALIDARG;
    }
    if (SUCCEEDED(hr)) {
        hr = IWICImagingFactory_CreateFormatConverter(factory, &converter);
    }
    if (SUCCEEDED(hr)) {
        hr = IWICFormatConverter_Initialize(converter, (IWICBitmapSource *)frame, &GUID_WICPixelFormat32bppBGRA,
                                            WICBitmapDitherTypeNone, NULL, 0, WICBitmapPaletteTypeCustom);
    }
    if (SUCCEEDED(hr) && image_create(image, (int)w, (int)h)) {
        hr = E_OUTOFMEMORY;
    }
    if (SUCCEEDED(hr)) {
        hr = IWICFormatConverter_CopyPixels(converter, NULL, w * 4, w * h * 4, (BYTE *)image->data);
    }
    if (FAILED(hr)) {
        image_free(image);
    }
    if (converter) {
        IWICFormatConverter_Release(converter);
    }
    if (frame) {
        IWICBitmapFrameDecode_Release(frame);
    }
    if (decoder) {
        IWICBitmapDecoder_Release(decoder);
    }
    if (factory) {
        IWICImagingFactory_Release(factory);
    }
    return hr;
}

/* 只写入测试进程创建的临时路径，验证 PNG 文件头和尺寸。 */
static int test_png(void)
{
    Image im = {0};
    CHECK(!image_create(&im, 17, 29));
    wchar_t dir[MAX_PATH], path[MAX_PATH];
    CHECK(GetTempPathW(MAX_PATH, dir) && GetTempFileNameW(dir, L"snp", 0, path));
    CHECK(image_save(&im, path) == S_OK);
    FILE *f = _wfopen(path, L"rb");
    CHECK(f);
    unsigned char b[24];
    CHECK(fread(b, 1, sizeof(b), f) == sizeof(b));
    fclose(f);
    Image back = {0};
    CHECK(image_load(&back, path) == S_OK && back.width == 17 && back.height == 29);
    image_free(&back);
    DeleteFileW(path);
    CHECK(wcslen(path) + 5 < MAX_PATH);
    wcscat(path, L".jpg");
    CHECK(image_save(&im, path) == S_OK && image_load(&back, path) == S_OK);
    CHECK(back.width == 17 && back.height == 29);
    image_free(&back);
    DeleteFileW(path);
    image_free(&im);
    CHECK(memcmp(b, "\x89PNG\r\n\x1a\n", 8) == 0 && b[19] == 17 && b[23] == 29);
    return 0;
}

/* 测试环境使用与宿主相同的 STA。 */
int main(void)
{
    CHECK(SUCCEEDED(OleInitialize(NULL)));
    COLORREF p[256], q[256];
    gradient_palette(RGB(243,62,59),0,p);
    gradient_palette(RGB(243,62,59),1,q);
    CHECK(p[0] == p[255] && p[0] != q[0] && p[64] != p[192]);
    CHECK(GetGValue(p[90]) > GetRValue(p[90]) && GetBValue(p[170]) > GetRValue(p[170]));
    CHECK(!test_stitch());
    CHECK(!test_longshot());
    CHECK(!test_badge());
    CHECK(!test_render());
    CHECK(!test_png());
    OleUninitialize();
    return 0;
}
