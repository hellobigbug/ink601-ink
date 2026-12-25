/* ink_svc_font.h —— 字形缓存（ADR-06：单层 + 统一一致性封装）
 *
 * 原厂「雪花」（残字 / 错字闪烁）有三个叠加根因，缺一不可：
 *   ① GPU persist 缓存写入后没有 dcache clean —— CPU 以为写进去了，
 *      DMA/EPIC 读到的是旧数据，于是屏幕上出现「上一次渲染的残字」；
 *   ② 缓存键只比裸指针、没有代际（generation）校验 —— 字体卸载后内存被复用，
 *      旧键仍然命中，返回的是别的字形的位图；
 *   ③ 读写无锁 —— 渲染线程与 UI 线程并发踩同一张哈希表，链表被写坏后
 *      随机返回错字。
 *
 * INK601 的对策全部封装在 ink_font_glyph() 内部，调用方不可能漏掉：
 *   命中   → dcache invalidate(位图区间) → 返回
 *   未命中 → FreeType 渲染 → 打包 4bpp → dcache clean(位图区间) → 入表 → 返回
 *   + 每个条目带 gen，字体卸载/切换时 gen++，旧条目自动作废
 *   + 整张表由 ink_cache_mutex 保护
 * 并且不保留任何 GPU 裸指针 persist 表。
 */
#ifndef INK601_SVC_INK_SVC_FONT_H
#define INK601_SVC_INK_SVC_FONT_H

#include "ink601/ink_types.h"
#include "ink601/ink_config.h"
#include "ink601/hal/ink_hal.h"

/* 4bpp 灰度字形位图：每行按 (width+1)/2 字节打包，高位在前（ADR-03）。 */
typedef struct {
    uint32_t glyph_id;
    uint16_t size_px;
    int16_t bitmap_left;
    int16_t bitmap_top;
    uint16_t width;
    uint16_t height;
    uint16_t row_stride; /* 每行字节数 = (width + 1) / 2 */
    uint16_t advance_x; /* 像素 advance */
    uint32_t gen;       /* 入表时的字体代际 */
    uint8_t *bitmap;    /* 4bpp 打包数据，长度 = row_stride * height */
} ink_glyph_t;

typedef struct ink_font ink_font_t;

/* 打开字体并绑定字号。size_px 取 8..128 任意整数，不做档位吸附（ADR-05）。 */
ink_err_t ink_font_open(ink_font_t **out, const char *path, uint16_t size_px);
void ink_font_close(ink_font_t *f);

/* 取字形：一致性封装全在这个函数里。返回的指针在 ink_font_close /
 * ink_font_cache_invalidate 之前保持有效。 */
const ink_glyph_t *ink_font_glyph(ink_font_t *f, uint32_t glyph_id, uint16_t size_px);

/* 代际失效：gen++ 后旧条目全部作废（下次取字形会重新渲染）。 */
void ink_font_cache_invalidate(ink_font_t *f);
uint32_t ink_font_generation(const ink_font_t *f);

/* 统计：用于测试与运行期观测。 */
uint32_t ink_font_cache_bytes(const ink_font_t *f);
uint32_t ink_font_cache_count(const ink_font_t *f);
uint32_t ink_font_cache_hits(const ink_font_t *f);
uint32_t ink_font_cache_misses(const ink_font_t *f);

/* 字形度量：给排版管线用。advance 为整数像素（测试用固定 advance 表，
 * 目标上由 FreeType 提供）。 */
ink_err_t ink_font_advance(ink_font_t *f, uint32_t glyph_id, uint16_t size_px,
                           uint16_t *out_advance);

/* ---- 外部符号：FreeType（不引入源码，只声明 + 主机桩） ---- */
typedef struct {
    uint32_t rows;
    uint32_t width;
    int32_t pitch;
    uint8_t *buffer;
    uint16_t advance_x;
    int16_t bitmap_left;
    int16_t bitmap_top;
} ink_ft_bitmap_t;

typedef struct {
    uint32_t glyph_id;
    uint16_t size_px;
    ink_ft_bitmap_t bmp;
} ink_ft_glyph_t;

/* 目标构建链接到真实 FreeType；主机构建由 svc_font.c 内的桩实现。 */
extern int ink_ft_set_pixel_sizes(void *face, uint16_t size_px);
extern int ink_ft_load_glyph(void *face, uint32_t glyph_id, ink_ft_glyph_t *out);

#endif /* INK601_SVC_INK_SVC_FONT_H */
