#pragma once

#include "FreeRdpApi.h"
#include <memory>
#include <vector>

namespace remote {

// The decoder owns the masks. CreateIconIndirect copies the two bitmaps, so the
// UI can retain the result independently of FreeRDP's pointer cache.
inline std::shared_ptr<void> MakeRemotePointer(const rdpPointer& pointer, const gdiPalette* palette) {
    const auto w = pointer.width, h = pointer.height;
    if (!w || !h || w > 384 || h > 384 || pointer.xPos >= w || pointer.yPos >= h ||
        !pointer.xorMaskData || !pointer.lengthXorMask) return {};
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = static_cast<LONG>(w);
    info.bmiHeader.biHeight = -static_cast<LONG>(h);
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    info.bmiHeader.biCompression = BI_RGB;
    void* data = nullptr;
    HBITMAP color = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &data, nullptr, 0);
    if (!color) return {};
    HICON icon = nullptr;
    if (GetFreeRdpApi().convertPointer(static_cast<BYTE*>(data), PIXEL_FORMAT_BGRA32, w*4, 0, 0, w, h,
        pointer.xorMaskData, pointer.lengthXorMask, pointer.andMaskData, pointer.lengthAndMask,
        pointer.xorBpp, palette)) {
        const unsigned stride = ((w + 15) / 16) * 2;
        std::vector<BYTE> bits(stride * h);
        const auto pixels = static_cast<const BYTE*>(data);
        for (unsigned y = 0; y < h; ++y)
            for (unsigned x = 0; x < w; ++x)
                if (!pixels[(y*w+x)*4+3]) bits[y*stride+x/8] |= BYTE(0x80u >> (x%8));
        HBITMAP mask = CreateBitmap(w, h, 1, 1, bits.data());
        if (mask) {
            ICONINFO cursor{FALSE, pointer.xPos, pointer.yPos, mask, color};
            icon = CreateIconIndirect(&cursor);
            DeleteObject(mask);
        }
    }
    DeleteObject(color);
    if (!icon) return {};
    return {icon, [](void* value) { DestroyIcon(static_cast<HICON>(value)); }};
}

} // namespace remote
