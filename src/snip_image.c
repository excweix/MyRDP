/* 2026-12-22 Codex: 采用 Win32 DIB 和 WIC，截图数据不会离开本机。 */
#define COBJMACROS
#include "snip_image.h"
#include <wincodec.h>
#include <string.h>
#include <stdbool.h>
#include <wchar.h>

/* 必须先将旧对象选回 DC，避免 DeleteObject 失败。 */
void image_free(Image *image)
{
    if (image->previous) {
        SelectObject(image->dc, image->previous);
    }
    if (image->bitmap) {
        DeleteObject(image->bitmap);
    }
    if (image->dc) {
        DeleteDC(image->dc);
    }
    *image = (Image){0};
}

/* 限制每幅图为 256 MiB，保证 WIC 的字节数和 GDI 坐标可表示。 */
DWORD image_create(Image *image, int width, int height)
{
    if (!image || image->dc || width <= 0 || height <= 0 || width > 32767 || height > 32767 ||
        (uint64_t)width * height > 67108864) {
        return ERROR_INVALID_PARAMETER;
    }
    BITMAPINFO info = {0};
    info.bmiHeader = (BITMAPINFOHEADER){sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    image->dc = CreateCompatibleDC(NULL);
    void *bits = NULL;
    if (image->dc) {
        image->bitmap = CreateDIBSection(image->dc, &info, DIB_RGB_COLORS, &bits, NULL, 0);
        if (image->bitmap) {
            image->previous = SelectObject(image->dc, image->bitmap);
        }
    }
    if (!image->previous || !bits) {
        image_free(image);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    image->width = width;
    image->height = height;
    image->data = bits;
    return ERROR_SUCCESS;
}

/* CF_DIB 使用正高度，从末行开始，兼容远程桌面剪贴板。 */
DWORD image_copy(HWND owner, const Image *image)
{
    if (!owner || !image || !image->data) {
        return ERROR_INVALID_PARAMETER;
    }
    size_t stride = (size_t)image->width * 4;
    HGLOBAL block = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPINFOHEADER) + stride * image->height);
    if (!block) {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    BITMAPINFOHEADER *header = GlobalLock(block);
    if (!header) {
        GlobalFree(block);
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    *header = (BITMAPINFOHEADER){sizeof(*header), image->width, image->height, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    GdiFlush();
    for (int y = 0; y < image->height; y++) {
        memcpy((BYTE *)(header + 1) + stride * y, image->data + (image->height - 1 - y) * image->width, stride);
    }
    GlobalUnlock(block);
    for (int attempt = 0; attempt < 12; ++attempt) {
        if (!OpenClipboard(owner)) {
            Sleep(8);
            continue;
        }
        if (EmptyClipboard() && SetClipboardData(CF_DIB, block)) {
            block = NULL;
        }
        CloseClipboard();
        break;
    }
    if (block) {
        GlobalFree(block);
        return ERROR_BUSY;
    }
    return ERROR_SUCCESS;
}

/* 显式转为 24 位 BGR，不将 GDI 保留字节误写成透明通道。 */
static HRESULT write_pixels(IWICBitmapFrameEncode *frame, const Image *image)
{
    WICPixelFormatGUID format = GUID_WICPixelFormat24bppBGR;
    HRESULT hr = IWICBitmapFrameEncode_SetPixelFormat(frame, &format);
    if (FAILED(hr) || !IsEqualGUID(&format, &GUID_WICPixelFormat24bppBGR)) {
        return E_FAIL;
    }
    UINT stride = (UINT)image->width * 3;
    BYTE *row = HeapAlloc(GetProcessHeap(), 0, stride);
    if (!row) {
        return E_OUTOFMEMORY;
    }
    GdiFlush();
    for (int y = 0; y < image->height && SUCCEEDED(hr); y++) {
        for (int x = 0; x < image->width; x++) {
            memcpy(row + x * 3, &image->data[y * image->width + x], 3);
        }
        hr = IWICBitmapFrameEncode_WritePixels(frame, 1, stride, stride, row);
    }
    HeapFree(GetProcessHeap(), 0, row);
    return hr;
}

/* 同目录临时文件编码完成后再替换目标，失败不破坏已有图片。 */
HRESULT image_save(const Image *image, const wchar_t *path)
{
    if (!image || !image->data || !path || !*path || wcslen(path) > MAX_PATH - 20) {
        return E_INVALIDARG;
    }
    const wchar_t *ext = wcsrchr(path, L'.');
    bool jpeg = ext && (!_wcsicmp(ext, L".jpg") || !_wcsicmp(ext, L".jpeg"));
    wchar_t temp[MAX_PATH];
    swprintf(temp, MAX_PATH, L"%ls.%08lx.tmp", path, GetCurrentProcessId());
    HANDLE file = CreateFileW(temp, GENERIC_WRITE, 0, NULL, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        return HRESULT_FROM_WIN32(GetLastError());
    }
    CloseHandle(file);
    IWICImagingFactory *factory = NULL;
    IWICStream *stream = NULL;
    IWICBitmapEncoder *encoder = NULL;
    IWICBitmapFrameEncode *frame = NULL;
    HRESULT hr = CoCreateInstance(&CLSID_WICImagingFactory, NULL, CLSCTX_INPROC_SERVER, &IID_IWICImagingFactory,
                                  (void **)&factory);
    if (SUCCEEDED(hr)) {
        hr = IWICImagingFactory_CreateStream(factory, &stream);
    }
    if (SUCCEEDED(hr)) {
        hr = IWICStream_InitializeFromFilename(stream, temp, GENERIC_WRITE);
    }
    if (SUCCEEDED(hr)) {
        hr = IWICImagingFactory_CreateEncoder(factory, jpeg ? &GUID_ContainerFormatJpeg : &GUID_ContainerFormatPng,
                                              NULL, &encoder);
    }
    if (SUCCEEDED(hr)) {
        hr = IWICBitmapEncoder_Initialize(encoder, (IStream *)stream, WICBitmapEncoderNoCache);
    }
    if (SUCCEEDED(hr)) {
        hr = IWICBitmapEncoder_CreateNewFrame(encoder, &frame, NULL);
    }
    if (SUCCEEDED(hr)) {
        hr = IWICBitmapFrameEncode_Initialize(frame, NULL);
    }
    if (SUCCEEDED(hr)) {
        hr = IWICBitmapFrameEncode_SetSize(frame, image->width, image->height);
    }
    if (SUCCEEDED(hr)) {
        hr = write_pixels(frame, image);
    }
    if (SUCCEEDED(hr)) {
        hr = IWICBitmapFrameEncode_Commit(frame);
    }
    if (SUCCEEDED(hr)) {
        hr = IWICBitmapEncoder_Commit(encoder);
    }
    if (frame) {
        IWICBitmapFrameEncode_Release(frame);
    }
    if (encoder) {
        IWICBitmapEncoder_Release(encoder);
    }
    if (stream) {
        IWICStream_Release(stream);
    }
    if (factory) {
        IWICImagingFactory_Release(factory);
    }
    if (SUCCEEDED(hr) && !MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING)) {
        hr = HRESULT_FROM_WIN32(GetLastError());
    }
    if (FAILED(hr)) {
        DeleteFileW(temp);
    }
    return hr;
}
