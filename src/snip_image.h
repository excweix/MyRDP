/* 2026-12-22 Codex: 截图缓冲、滚动拼接和本地输出。 */
#ifndef MYRDP_SNIP_IMAGE_H
#define MYRDP_SNIP_IMAGE_H
#include <windows.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
typedef struct {
    HDC dc;
    HBITMAP bitmap;
    HGDIOBJ previous;
    uint32_t *data;
    int width, height;
} Image;

/* 目标必须零初始化。分配成功后由调用方通过 image_free 释放。 */
DWORD image_create(Image *image, int width, int height);
void image_free(Image *image);
typedef struct Stitch Stitch;
DWORD stitch_push(Stitch **state, Image *out, const Image *frame);
BOOL stitch_undo(Stitch *state, Image *out);
BOOL stitch_transparent(const Stitch *state);
void stitch_free(Stitch *state);
/* 将顶部朝上的 BGRX 像素复制到剪贴板或编码为 PNG 或 JPEG，所有权仍归调用方。 */
DWORD image_copy(HWND owner, const Image *image);
HRESULT image_save(const Image *image, const wchar_t *path);
#ifdef __cplusplus
}
#endif
#endif
