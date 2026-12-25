#pragma once

#include <stdint.h>
#include "ui_hanzi.h"

/* 没有外挂补字库时这些入口不会产生有效字形，保留空实现供字体引擎回退路径编译。 */
static inline void ui_hanzi_aa_bounds(const uint8_t *record, int px,
                                      int *x0, int *y0, int *x1, int *y1) {
    (void)record;
    (void)px;
    *x0 = 0;
    *y0 = 0;
    *x1 = 0;
    *y1 = 0;
}

static inline void ui_hanzi_aa_raster(const uint8_t *record, int px,
                                      int x0, int y0, int width, int height,
                                      uint8_t *out, const uint8_t cover[256]) {
    (void)record;
    (void)px;
    (void)x0;
    (void)y0;
    (void)out;
    (void)cover;
    if (width > 0 && height > 0 && out)
        for (int i = 0; i < width * height; ++i) out[i] = 0;
}
