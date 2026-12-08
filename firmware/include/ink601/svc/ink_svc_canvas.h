/* ink_svc_canvas.h —— 4bpp 帧缓冲画布（ADR-03）
 *
 * 帧缓冲：758 宽 × 1032 行（物理高度），行步进 758 px = 379 B/行，总 391128 B。
 * 4bpp 打包规则：2 像素/字节，**高位在前**（偶数像素在 nibble 高位）。
 * 灰度值语义：0 = 黑，15 = 白（--paper）。
 *
 * 字形 8bpp → 4bpp 用 g >> 4（16 灰），与面板灰阶对齐。原厂 A2（4 灰）
 * 被强行映射到 16 灰面板，边缘只剩 3 个过渡级 —— 这就是「官方字体毛刺感」。
 */
#ifndef INK601_SVC_INK_SVC_CANVAS_H
#define INK601_SVC_INK_SVC_CANVAS_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"
#include "ink601/svc/ink_svc_font.h"

typedef struct {
    uint8_t *fb;        /* 4bpp 缓冲，调用方提供（PSRAM） */
    int16_t w;          /* 逻辑宽度 758 */
    int16_t h;          /* 逻辑高度（绘制只用可视 1024） */
    int16_t stride_px;  /* 行步进像素 1032 */
    ink_rect_t dirty[INK_CANVAS_MAX_DIRTY];
    uint8_t dirty_count;
} ink_canvas_t;

ink_err_t ink_canvas_init(ink_canvas_t *c, uint8_t *fb, int16_t w, int16_t h, int16_t stride_px);

/* 整屏填色。gray 取 0..15。 */
void ink_canvas_clear(ink_canvas_t *c, uint8_t gray);

void ink_canvas_set_px(ink_canvas_t *c, int16_t x, int16_t y, uint8_t gray);
uint8_t ink_canvas_get_px(const ink_canvas_t *c, int16_t x, int16_t y);

/* 矩形填充（自动裁剪到画布边界）。 */
void ink_canvas_fill_rect(ink_canvas_t *c, const ink_rect_t *r, uint8_t gray);

/* 画字形：4bpp 位图按 alpha 混合到背景（fg = 前景灰度）。
 * 混合公式：out = bg + (fg - bg) * a / 15，a 为字形像素值。 */
void ink_canvas_blit_glyph(ink_canvas_t *c, const ink_glyph_t *g, int16_t x, int16_t y,
                           uint8_t fg);

/* 画 8bpp 灰度图（封面 / 图片解码中间结果），src 行步进 sw。 */
void ink_canvas_blit_8bpp(ink_canvas_t *c, const uint8_t *src, int16_t sw, int16_t sh, int16_t dx,
                          int16_t dy);

/* 纯函数打包/解包，供图片解码与测试使用。 */
void ink_canvas_pack_8bpp_to_4bpp(const uint8_t *src, size_t px_count, uint8_t *dst);
void ink_canvas_unpack_4bpp_to_8bpp(const uint8_t *src, size_t px_count, uint8_t *dst);

/* ---- 脏矩形 ----
 * 合并规则：与已有矩形「相交或贴边」即合并（墨水屏把紧挨的两块合成一次刷新
 * 比两次更省时间）；互不相干的保持独立；总数超过上限 8 时，把新矩形与最后
 * 一个槽位合并（宁可多刷一点，也不让脏区被丢弃导致残影）。 */
void ink_canvas_mark_dirty(ink_canvas_t *c, const ink_rect_t *r);
uint8_t ink_canvas_dirty_count(const ink_canvas_t *c);
const ink_rect_t *ink_canvas_dirty_get(const ink_canvas_t *c, uint8_t idx);
void ink_canvas_dirty_clear(ink_canvas_t *c);
ink_rect_t ink_canvas_dirty_bounds(const ink_canvas_t *c);

#endif /* INK601_SVC_INK_SVC_CANVAS_H */
