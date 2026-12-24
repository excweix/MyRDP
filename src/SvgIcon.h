#pragma once

#ifdef _WIN32
#include <windows.h>

namespace remote {
namespace svg {

// GDI+ must be initialized before any DrawIcon call.
bool Initialize();
void Shutdown();

// Renders assets/icons/<name>.svg tinted with `color` into a square of `size` pixels.
// Falls back to the embedded copy of the same SVG data when the file is unavailable.
void DrawIcon(HDC dc, const wchar_t* name, int x, int y, int size, COLORREF color);

} // namespace svg
} // namespace remote

#endif
