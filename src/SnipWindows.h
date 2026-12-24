#pragma once
#include "snip_image.h"

/* Local coordinates in the frozen desktop bitmap. No remote HWNDs. */
enum { SNIP_MAX_BOXES = 96 };
typedef struct {
    HWND root;
    RECT viewport;
    RECT boxes[SNIP_MAX_BOXES];
    unsigned count;
} SnipWindows;

#ifdef __cplusplus
extern "C" {
#endif
void snip_detect_windows(SnipWindows *map, const Image *image, RECT viewport);
BOOL snip_window_at(const SnipWindows *map, POINT point, const RECT *current, int step, RECT *result);
#ifdef __cplusplus
}
#endif
