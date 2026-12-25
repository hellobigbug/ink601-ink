/* svc_font.c —— 字形缓存：单层 + 统一一致性封装（ADR-06）
 *
 * ★ 原厂「雪花」的三个叠加根因（缺一不可）：
 *   ① GPU persist 缓存写入后没有 dcache clean
 *      → CPU 以为位图已经写进内存，DMA/EPIC 引擎读到的是旧数据，
 *        屏幕上出现「上一次渲染的残字」；
 *   ② 缓存键只比裸指针、没有代际（generation）校验
 *      → 字体卸载后内存被别的对象复用，旧键仍然命中，
 *        返回的是完全不相干的字形位图；
 *   ③ 读写无锁
 *      → 渲染线程与 UI 线程并发改同一张哈希表，链表被写坏后随机返回错字。
 *
 * INK601 的对策全部封在 ink_font_glyph() 内部，调用方不可能漏掉：
 *   命中   → dcache invalidate(位图区间) → 返回
 *   未命中 → FreeType 渲染 → 打包 4bpp → dcache clean(位图区间) → 入表 → 返回
 *   + 每个条目带 gen，字体卸载/切换时 gen++，旧条目立即作废并回收
 *   + 整张表由 ink_cache_mutex 保护（禁止在持锁时调用阻塞式 EPD 刷新）
 *   + 不保留任何 GPU 裸指针 persist 表
 */
#include "ink601/svc/ink_svc_font.h"
#include "ink601/svc/ink_svc_canvas.h"
#include "ink601/svc/ink_svc_crc.h"
#include "ink601/svc/ink_svc_fs.h"

typedef struct {
    bool used;
    uint32_t glyph_id;
    uint16_t size_px;
    uint32_t gen;
    uint32_t tick;    /* LRU 时间戳 */
    uint16_t bmp_len; /* 位图字节数 */
    ink_glyph_t glyph;
} ink_font_slot_t;

struct ink_font {
    uint32_t font_id;
    uint32_t gen;
    uint16_t size_px;
    uint32_t tick;
    uint32_t cache_bytes;
    uint32_t cache_cap;
    uint32_t slot_count;
    uint32_t hits;
    uint32_t misses;
    char path[INK_FS_PATH_MAX];
    ink_font_slot_t slots[INK_FONT_CACHE_SLOTS];
    ink_hal_mutex_t lock; /* 即 ADR-13 的 ink_cache_mutex */
};

#if defined(INK_HOST)
/* ---- 主机桩：FreeType 的替身 ----
 * 生成一个确定性的方块字形：尺寸取字号的一半，灰度按 (x+y+glyph_id) 变化。
 * 目的是让「缓存命中/未命中、generation 失效、dcache 调用次数」这些行为
 * 可以在主机上被断言，而不是留到目标板上靠肉眼找雪花。 */
static uint16_t s_ft_size = 24u;
static uint8_t s_ft_buf[128u * 128u];

int ink_ft_set_pixel_sizes(void *face, uint16_t size_px)
{
    INK_UNUSED(face);
    s_ft_size = size_px;
    return 0;
}

int ink_ft_load_glyph(void *face, uint32_t glyph_id, ink_ft_glyph_t *out)
{
    uint32_t w;
    uint32_t h;
    uint32_t x;
    uint32_t y;

    INK_UNUSED(face);
    if (out == NULL) {
        return -1;
    }
    w = (uint32_t)s_ft_size / 2u;
    h = (uint32_t)s_ft_size / 2u;
    if (w == 0u) {
        w = 1u;
    }
    if (h == 0u) {
        h = 1u;
    }
    if (w > 128u) {
        w = 128u;
    }
    if (h > 128u) {
        h = 128u;
    }
    for (y = 0; y < h; ++y) {
        for (x = 0; x < w; ++x) {
            s_ft_buf[(y * w) + x] = (uint8_t)((((x + y) + glyph_id) & 0x0Fu) * 17u);
        }
    }
    out->glyph_id = glyph_id;
    out->size_px = s_ft_size;
    out->bmp.rows = h;
    out->bmp.width = w;
    out->bmp.pitch = (int32_t)w;
    out->bmp.buffer = s_ft_buf;
    out->bmp.advance_x = (uint16_t)(w + 1u);
    out->bmp.bitmap_left = 0;
    out->bmp.bitmap_top = (int16_t)h;
    return 0;
}
#endif /* INK_HOST */

ink_err_t ink_font_open(ink_font_t **out, const char *path, uint16_t size_px)
{
    ink_font_t *f;

    if ((out == NULL) || (path == NULL)) {
        return INK_ERR_ARG;
    }
    /* 字号 8..128 任意整数，不做档位吸附（ADR-05）。 */
    if ((size_px < INK_FONT_SIZE_MIN) || (size_px > INK_FONT_SIZE_MAX)) {
        return INK_ERR_RANGE;
    }
    f = (ink_font_t *)ink_hal_sram_alloc(sizeof(ink_font_t));
    if (f == NULL) {
        return INK_ERR_NOMEM;
    }
    ink_mem_set(f, 0, sizeof(*f));
    f->font_id = ink_crc32(path, ink_str_len(path));
    f->gen = 1u;
    f->size_px = size_px;
    f->cache_cap = INK_FONT_CACHE_BYTES;
    if (ink_str_copy(f->path, sizeof(f->path), path) != INK_OK) {
        ink_hal_sram_free(f);
        return INK_ERR_OVERFLOW;
    }
    *out = f;
    return INK_OK;
}

void ink_font_close(ink_font_t *f)
{
    uint32_t i;

    if (f == NULL) {
        return;
    }
    for (i = 0; i < INK_FONT_CACHE_SLOTS; ++i) {
        if (f->slots[i].used && (f->slots[i].glyph.bitmap != NULL)) {
            ink_hal_psram_free(f->slots[i].glyph.bitmap);
        }
    }
    ink_hal_sram_free(f);
}

/* 线性扫描 256 个槽位：单层缓存的键是 (font_id, glyph_id, size_px)，
 * 命中率高的原因是字形分布集中（同一页反复用同一批字），
 * 换成哈希表在 MCU 上省下的几十个周期抵不过多出来的间接寻址。 */
static ink_font_slot_t *slot_find(ink_font_t *f, uint32_t glyph_id, uint16_t size_px)
{
    uint32_t i;

    for (i = 0; i < INK_FONT_CACHE_SLOTS; ++i) {
        ink_font_slot_t *s = &f->slots[i];
        if (s->used && (s->glyph_id == glyph_id) && (s->size_px == size_px)) {
            return s;
        }
    }
    return NULL;
}

static void slot_release(ink_font_t *f, ink_font_slot_t *s)
{
    if (!s->used) {
        return;
    }
    if (s->glyph.bitmap != NULL) {
        ink_hal_psram_free(s->glyph.bitmap);
        s->glyph.bitmap = NULL;
    }
    if (f->cache_bytes >= (uint32_t)s->bmp_len) {
        f->cache_bytes -= (uint32_t)s->bmp_len;
    } else {
        f->cache_bytes = 0u;
    }
    if (f->slot_count > 0u) {
        f->slot_count--;
    }
    s->used = false;
}

static ink_font_slot_t *slot_lru(ink_font_t *f)
{
    ink_font_slot_t *v = NULL;
    uint32_t i;

    for (i = 0; i < INK_FONT_CACHE_SLOTS; ++i) {
        if (f->slots[i].used && ((v == NULL) || (f->slots[i].tick < v->tick))) {
            v = &f->slots[i];
        }
    }
    return v;
}

static ink_font_slot_t *slot_pick(ink_font_t *f, uint16_t need)
{
    uint32_t i;
    ink_font_slot_t *victim;

    for (i = 0; i < INK_FONT_CACHE_SLOTS; ++i) {
        if (!f->slots[i].used) {
            return &f->slots[i];
        }
    }
    victim = slot_lru(f);
    if (victim == NULL) {
        return NULL;
    }
    slot_release(f, victim);
    /* 容量预算：默认 2 MB。淘汰到装得下为止。 */
    while (((f->cache_bytes + (uint32_t)need) > f->cache_cap) && (f->slot_count > 0u)) {
        ink_font_slot_t *v = slot_lru(f);
        if (v == NULL) {
            break;
        }
        slot_release(f, v);
    }
    return victim;
}

static ink_err_t glyph_render(ink_font_t *f, uint32_t glyph_id, uint16_t size_px,
                              ink_font_slot_t **out_slot)
{
    ink_ft_glyph_t fg;
    ink_font_slot_t *s;
    uint8_t *bmp;
    uint16_t stride;
    uint32_t len;
    uint32_t y;
    uint32_t x;
    int32_t pitch;
    size_t row_step;
    const uint8_t *base;

    if (ink_ft_set_pixel_sizes(NULL, size_px) != 0) {
        return INK_ERR_IO;
    }
    if (ink_ft_load_glyph(NULL, glyph_id, &fg) != 0) {
        return INK_ERR_IO;
    }
    stride = (uint16_t)(((uint32_t)fg.bmp.width + 1u) / 2u);
    len = (uint32_t)stride * (uint32_t)fg.bmp.rows;
    if (len == 0u) {
        len = 1u;
    }
    if (len > 0xFFFFu) {
        return INK_ERR_NOMEM;
    }

    s = slot_pick(f, (uint16_t)len);
    if (s == NULL) {
        return INK_ERR_NOMEM;
    }
    if (s->used) {
        slot_release(f, s); /* 复用同键的失效条目 */
    }

    bmp = (uint8_t *)ink_hal_psram_alloc((size_t)len);
    if (bmp == NULL) {
        return INK_ERR_NOMEM;
    }
    ink_mem_set(bmp, 0, (size_t)len);

    /* FreeType 的 pitch 可能为负（位图自下而上），统一处理。 */
    pitch = fg.bmp.pitch;
    row_step = (pitch < 0) ? (size_t)(-pitch) : (size_t)pitch;
    base = fg.bmp.buffer;
    if ((pitch < 0) && (fg.bmp.rows > 0u)) {
        base += row_step * (size_t)(fg.bmp.rows - 1u);
    }
    for (y = 0; y < fg.bmp.rows; ++y) {
        const uint8_t *row = base + ((size_t)y * row_step);
        uint8_t *dst = bmp + ((size_t)y * (size_t)stride);
        for (x = 0; x < fg.bmp.width; ++x) {
            uint8_t v = (uint8_t)(row[x] >> 4); /* 8bpp → 4bpp（ADR-03） */
            if ((x & 1u) == 0u) {
                dst[x >> 1] = (uint8_t)(v << 4);
            } else {
                dst[x >> 1] = (uint8_t)(dst[x >> 1] | v);
            }
        }
    }

    s->used = true;
    s->glyph_id = glyph_id;
    s->size_px = size_px;
    s->gen = f->gen;
    s->bmp_len = (uint16_t)len;
    s->glyph.glyph_id = glyph_id;
    s->glyph.size_px = size_px;
    s->glyph.bitmap_left = fg.bmp.bitmap_left;
    s->glyph.bitmap_top = fg.bmp.bitmap_top;
    s->glyph.width = (uint16_t)fg.bmp.width;
    s->glyph.height = (uint16_t)fg.bmp.rows;
    s->glyph.row_stride = stride;
    s->glyph.advance_x = fg.bmp.advance_x;
    s->glyph.gen = f->gen;
    s->glyph.bitmap = bmp;
    f->cache_bytes += len;
    f->slot_count++;
    *out_slot = s;
    return INK_OK;
}

const ink_glyph_t *ink_font_glyph(ink_font_t *f, uint32_t glyph_id, uint16_t size_px)
{
    ink_font_slot_t *s;
    const ink_glyph_t *ret = NULL;

    if (f == NULL) {
        return NULL;
    }
    /* 整张表由互斥锁保护：渲染线程与 UI 线程不并发踩同一张表（根因 ③）。 */
    ink_hal_mutex_lock(&f->lock);

    s = slot_find(f, glyph_id, size_px);
    if ((s != NULL) && (s->gen == f->gen)) {
        /* 命中：代际校验通过（根因 ②），然后 invalidate 让 CPU 读到 DMA 写的最新数据。 */
        s->tick = ++f->tick;
        f->hits++;
        ink_hal_dcache_invalidate(s->glyph.bitmap, (size_t)s->bmp_len);
        ret = &s->glyph;
    } else {
        /* 未命中：渲染 → 打包 → clean，让外设看到 CPU 刚写的内容（根因 ①）。 */
        f->misses++;
        if (glyph_render(f, glyph_id, size_px, &s) == INK_OK) {
            s->tick = ++f->tick;
            ink_hal_dcache_clean(s->glyph.bitmap, (size_t)s->bmp_len);
            ret = &s->glyph;
        }
    }

    ink_hal_mutex_unlock(&f->lock);
    return ret;
}

void ink_font_cache_invalidate(ink_font_t *f)
{
    uint32_t i;

    if (f == NULL) {
        return;
    }
    ink_hal_mutex_lock(&f->lock);
    f->gen++;
    /* 代际已经让旧条目失效；这里顺手立刻回收内存，避免切换字体后
     * 2 MB 缓存被旧字形白占。 */
    for (i = 0; i < INK_FONT_CACHE_SLOTS; ++i) {
        if (f->slots[i].used && (f->slots[i].gen != f->gen)) {
            slot_release(f, &f->slots[i]);
        }
    }
    ink_hal_mutex_unlock(&f->lock);
}

uint32_t ink_font_generation(const ink_font_t *f)
{
    return (f == NULL) ? 0u : f->gen;
}

uint32_t ink_font_cache_bytes(const ink_font_t *f)
{
    return (f == NULL) ? 0u : f->cache_bytes;
}

uint32_t ink_font_cache_count(const ink_font_t *f)
{
    return (f == NULL) ? 0u : f->slot_count;
}

uint32_t ink_font_cache_hits(const ink_font_t *f)
{
    return (f == NULL) ? 0u : f->hits;
}

uint32_t ink_font_cache_misses(const ink_font_t *f)
{
    return (f == NULL) ? 0u : f->misses;
}

ink_err_t ink_font_advance(ink_font_t *f, uint32_t glyph_id, uint16_t size_px,
                           uint16_t *out_advance)
{
    const ink_glyph_t *g;

    if ((f == NULL) || (out_advance == NULL)) {
        return INK_ERR_ARG;
    }
    g = ink_font_glyph(f, glyph_id, size_px);
    if (g == NULL) {
        return INK_ERR_NOT_FOUND;
    }
    *out_advance = g->advance_x;
    return INK_OK;
}
