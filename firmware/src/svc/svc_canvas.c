/* svc_canvas.c —— 4bpp 帧缓冲画布与脏矩形（ADR-03）
 *
 * 帧缓冲布局：行步进 758 px（= 379 B），可视高度 1024，物理高度 1032。
 * 4bpp 打包：2 像素/字节，偶数像素在高位 nibble。
 *
 * 脏矩形合并策略：相交或贴边即合并（一次刷新比两次省时间）；
 * 超过 8 个时把新矩形并入最后一个槽位 —— 宁可多刷一点，
 * 也不能让脏区被静默丢弃（丢脏区 = 屏幕永久残影）。
 */
#include "ink601/svc/ink_svc_canvas.h"

ink_err_t ink_canvas_init(ink_canvas_t *c, uint8_t *fb, int16_t w, int16_t h, int16_t stride_px)
{
    if ((c == NULL) || (fb == NULL) || (w <= 0) || (h <= 0) || (stride_px < w)) {
        return INK_ERR_ARG;
    }
    c->fb = fb;
    c->w = w;
    c->h = h;
    c->stride_px = stride_px;
    c->dirty_count = 0;
    return INK_OK;
}

void ink_canvas_clear(ink_canvas_t *c, uint8_t gray)
{
    uint8_t byte;
    size_t total;
    size_t i;

    if ((c == NULL) || (c->fb == NULL)) {
        return;
    }
    gray &= 0x0Fu;
    byte = (uint8_t)((gray << 4) | gray);
    total = (size_t)c->h * (size_t)(c->stride_px / 2);
    for (i = 0; i < total; ++i) {
        c->fb[i] = byte;
    }
}

void ink_canvas_set_px(ink_canvas_t *c, int16_t x, int16_t y, uint8_t gray)
{
    size_t off;
    uint8_t *p;

    if ((c == NULL) || (c->fb == NULL) || (x < 0) || (y < 0) || (x >= c->w) || (y >= c->h)) {
        return;
    }
    gray &= 0x0Fu;
    off = ((size_t)y * (size_t)c->stride_px) + (size_t)x;
    p = &c->fb[off >> 1];
    if ((off & 1u) == 0u) {
        *p = (uint8_t)((*p & 0x0Fu) | (uint8_t)(gray << 4));
    } else {
        *p = (uint8_t)((*p & 0xF0u) | gray);
    }
}

uint8_t ink_canvas_get_px(const ink_canvas_t *c, int16_t x, int16_t y)
{
    size_t off;
    uint8_t b;

    if ((c == NULL) || (c->fb == NULL) || (x < 0) || (y < 0) || (x >= c->w) || (y >= c->h)) {
        return 0;
    }
    off = ((size_t)y * (size_t)c->stride_px) + (size_t)x;
    b = c->fb[off >> 1];
    return ((off & 1u) == 0u) ? (uint8_t)(b >> 4) : (uint8_t)(b & 0x0Fu);
}

void ink_canvas_fill_rect(ink_canvas_t *c, const ink_rect_t *r, uint8_t gray)
{
    int16_t x0;
    int16_t y0;
    int16_t x1;
    int16_t y1;
    int16_t x;
    int16_t y;

    if ((c == NULL) || ink_rect_is_empty(r)) {
        return;
    }
    x0 = (r->x < 0) ? 0 : r->x;
    y0 = (r->y < 0) ? 0 : r->y;
    x1 = (int16_t)((int32_t)r->x + r->w);
    y1 = (int16_t)((int32_t)r->y + r->h);
    if (x1 > c->w) {
        x1 = c->w;
    }
    if (y1 > c->h) {
        y1 = c->h;
    }
    for (y = y0; y < y1; ++y) {
        for (x = x0; x < x1; ++x) {
            ink_canvas_set_px(c, x, y, gray);
        }
    }
}

void ink_canvas_blit_glyph(ink_canvas_t *c, const ink_glyph_t *g, int16_t x, int16_t y, uint8_t fg)
{
    int16_t gx;
    int16_t gy;

    if ((c == NULL) || (g == NULL) || (g->bitmap == NULL)) {
        return;
    }
    fg &= 0x0Fu;
    /* (x, y) 是笔位基线左端：位图左上角 = (x + bitmap_left, y - bitmap_top)。 */
    for (gy = 0; gy < (int16_t)g->height; ++gy) {
        const uint8_t *row = g->bitmap + ((size_t)gy * (size_t)g->row_stride);
        for (gx = 0; gx < (int16_t)g->width; ++gx) {
            uint8_t b = row[gx >> 1];
            uint8_t a = ((gx & 1) == 0) ? (uint8_t)(b >> 4) : (uint8_t)(b & 0x0Fu);
            int16_t dx = (int16_t)(x + g->bitmap_left + gx);
            int16_t dy = (int16_t)(y - g->bitmap_top + gy);
            uint8_t bg;
            int32_t v;

            if (a == 0u) {
                continue; /* 全透明像素直接跳过，省掉一次读改写 */
            }
            bg = ink_canvas_get_px(c, dx, dy);
            /* alpha 用 0..15 而不是 0..255：面板本身就是 16 灰，量化到 16 级
             * 可以让字缘过渡级与面板灰阶一一对应（ADR-03 的核心诉求）。 */
            v = (int32_t)bg + (((int32_t)fg - (int32_t)bg) * (int32_t)a) / 15;
            if (v < 0) {
                v = 0;
            }
            if (v > 15) {
                v = 15;
            }
            ink_canvas_set_px(c, dx, dy, (uint8_t)v);
        }
    }
}

void ink_canvas_blit_8bpp(ink_canvas_t *c, const uint8_t *src, int16_t sw, int16_t sh, int16_t dx,
                          int16_t dy)
{
    int16_t sy;
    int16_t sx;

    if ((c == NULL) || (src == NULL) || (sw <= 0) || (sh <= 0)) {
        return;
    }
    for (sy = 0; sy < sh; ++sy) {
        const uint8_t *row = src + ((size_t)sy * (size_t)sw);
        for (sx = 0; sx < sw; ++sx) {
            ink_canvas_set_px(c, (int16_t)(dx + sx), (int16_t)(dy + sy), (uint8_t)(row[sx] >> 4));
        }
    }
}

void ink_canvas_pack_8bpp_to_4bpp(const uint8_t *src, size_t px_count, uint8_t *dst)
{
    size_t i;

    if ((src == NULL) || (dst == NULL)) {
        return;
    }
    for (i = 0; i < px_count; ++i) {
        uint8_t v = (uint8_t)(src[i] >> 4);
        if ((i & 1u) == 0u) {
            dst[i >> 1] = (uint8_t)(v << 4);
        } else {
            dst[i >> 1] = (uint8_t)(dst[i >> 1] | v);
        }
    }
}

void ink_canvas_unpack_4bpp_to_8bpp(const uint8_t *src, size_t px_count, uint8_t *dst)
{
    size_t i;

    if ((src == NULL) || (dst == NULL)) {
        return;
    }
    for (i = 0; i < px_count; ++i) {
        uint8_t b = src[i >> 1];
        uint8_t v = ((i & 1u) == 0u) ? (uint8_t)(b >> 4) : (uint8_t)(b & 0x0Fu);
        /* v * 17 = v<<4 | v：把 0..15 线性映射回 0..255，解包后可再打包无损。 */
        dst[i] = (uint8_t)(v * 17u);
    }
}

/* 合并后可能让两个原本不相邻的矩形变得相邻，所以要反复扫到不动点。 */
static void dirty_coalesce(ink_canvas_t *c)
{
    bool changed = true;
    uint8_t i;

    while (changed) {
        changed = false;
        for (i = 0; (i + 1u) < c->dirty_count; ++i) {
            uint8_t j;
            for (j = (uint8_t)(i + 1u); j < c->dirty_count; ++j) {
                if (ink_rect_touch(&c->dirty[i], &c->dirty[j])) {
                    c->dirty[i] = ink_rect_union(&c->dirty[i], &c->dirty[j]);
                    /* 把尾部整体前移一格 */
                    {
                        uint8_t k;
                        for (k = j; (k + 1u) < c->dirty_count; ++k) {
                            c->dirty[k] = c->dirty[k + 1u];
                        }
                    }
                    c->dirty_count--;
                    changed = true;
                    break;
                }
            }
            if (changed) {
                break;
            }
        }
    }
}

void ink_canvas_mark_dirty(ink_canvas_t *c, const ink_rect_t *r)
{
    ink_rect_t nr;
    uint8_t i;

    if ((c == NULL) || ink_rect_is_empty(r)) {
        return;
    }
    nr = *r;
    if (nr.x < 0) {
        nr.w = (int16_t)(nr.w + nr.x);
        nr.x = 0;
    }
    if (nr.y < 0) {
        nr.h = (int16_t)(nr.h + nr.y);
        nr.y = 0;
    }
    if (((int32_t)nr.x + nr.w) > c->w) {
        nr.w = (int16_t)(c->w - nr.x);
    }
    if (((int32_t)nr.y + nr.h) > c->h) {
        nr.h = (int16_t)(c->h - nr.y);
    }
    if (ink_rect_is_empty(&nr)) {
        return;
    }

    for (i = 0; i < c->dirty_count; ++i) {
        if (ink_rect_touch(&c->dirty[i], &nr)) {
            c->dirty[i] = ink_rect_union(&c->dirty[i], &nr);
            dirty_coalesce(c);
            return;
        }
    }
    if (c->dirty_count < INK_CANVAS_MAX_DIRTY) {
        c->dirty[c->dirty_count] = nr;
        c->dirty_count++;
        return;
    }
    /* 槽位已满：并入最后一个，绝不丢弃脏区。 */
    c->dirty[INK_CANVAS_MAX_DIRTY - 1u] =
        ink_rect_union(&c->dirty[INK_CANVAS_MAX_DIRTY - 1u], &nr);
    dirty_coalesce(c);
}

uint8_t ink_canvas_dirty_count(const ink_canvas_t *c)
{
    return (c == NULL) ? 0u : c->dirty_count;
}

const ink_rect_t *ink_canvas_dirty_get(const ink_canvas_t *c, uint8_t idx)
{
    if ((c == NULL) || (idx >= c->dirty_count)) {
        return NULL;
    }
    return &c->dirty[idx];
}

void ink_canvas_dirty_clear(ink_canvas_t *c)
{
    if (c == NULL) {
        return;
    }
    c->dirty_count = 0;
}

ink_rect_t ink_canvas_dirty_bounds(const ink_canvas_t *c)
{
    ink_rect_t acc = ink_rect_make(0, 0, 0, 0);
    uint8_t i;

    if (c == NULL) {
        return acc;
    }
    for (i = 0; i < c->dirty_count; ++i) {
        acc = ink_rect_union(&acc, &c->dirty[i]);
    }
    return acc;
}
