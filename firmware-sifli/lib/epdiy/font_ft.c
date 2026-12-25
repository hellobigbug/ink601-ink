/**
 * @file font_ft.c
 * @brief Vector font engine for epdiy-epub reader using FreeType.
 *
 * 线程安全（P0-2 修复）：
 *   rasterize_glyph 成功返回时【仍持有 g_ft_mutex】，调用方必须在用完
 *   CachedGlyph（拷贝/绘制/测宽）后自行 rt_mutex_release，保证字形使用
 *   全程持锁 —— cache_clear/LRU 逐出不可能释放正在使用的 glyph（消除 UAF）。
 *   set_size/set_bold/deinit/cache_clear 的缓存清理与 metrics 重算全部
 *   纳入 g_ft_mutex；清缓存前先 preheat_stop（必须在锁外，否则死锁）。
 *   互斥锁开销约 1-2us，相比 TF 卡 I/O 的 2-10ms 可忽略。
 */
#include "epd_driver.h"
#include "font_ft.h"
#include "linebreak_rules.h"
#include "epub_mem.h"
#include "rtdbg.h"
#include <rtthread.h>
#include <string.h>
#include <stdlib.h>
#include <assert.h>
#include <math.h>

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_MULTIPLE_MASTERS_H
#include FT_OUTLINE_H
#include FT_ADVANCES_H

#undef LOG_TAG
#define LOG_TAG "font_ft"

extern rt_uint32_t heap_free_size(void);

/*==========================================================================
 * UTF-8 decoder
 *========================================================================*/
typedef struct { uint8_t mask; uint8_t lead; uint32_t beg; uint32_t end; int bits_stored; } utf_t;
static const utf_t utf_table[] = {
    {0b00111111, 0b10000000, 0,       0,        6},
    {0b01111111, 0b00000000, 0x0000,  0x007F,   7},
    {0b00011111, 0b11000000, 0x0080,  0x07FF,   5},
    {0b00001111, 0b11100000, 0x0800,  0xFFFF,   4},
    {0b00000111, 0b11110000, 0x10000, 0x10FFFF, 3},
};
static int utf8_len(uint8_t ch) {
    int len = 0;
    for (int i = 0; i < 5; i++) { if ((ch & ~utf_table[i].mask) == utf_table[i].lead) break; len++; }
    return len;
}
static uint32_t next_cp(const uint8_t **string) {
    if (**string == 0) return 0;
    int bytes = utf8_len(**string);
    const uint8_t *chr = *string;
    *string += bytes;
    int shift = utf_table[0].bits_stored * (bytes - 1);
    uint32_t codep = (*chr++ & utf_table[bytes].mask) << shift;
    for (int i = 1; i < bytes; i++, chr++) { shift -= utf_table[0].bits_stored; codep |= (*chr & utf_table[0].mask) << shift; }
    return codep;
}

/*==========================================================================
 * Glyph cache
 *========================================================================*/
typedef struct CachedGlyph {
    uint32_t codepoint; uint8_t width; uint8_t height; uint8_t advance_x;
    uint16_t size; uint8_t bold; uint8_t face;   /* 字形属于哪个字体/字号/字重：共存，不再互相清空 */
    int16_t left; int16_t top; uint8_t *bitmap_4bpp;
    struct CachedGlyph *hash_next, *lru_prev, *lru_next;
} CachedGlyph;

#define CACHE_HASH_SIZE  256
#define CACHE_HASH_MASK  (CACHE_HASH_SIZE - 1)
/* 字形缓存上限：3MB 时 PSRAM 池容易被打满导致 new 返回 NULL（未判空的 new 直接崩）。
 * 降到 1.5MB 后翻页仍能覆盖当前页常用字，LRU 淘汰多几次但不会把池吃干净。 */
#define CACHE_MAX_MEMORY (1536 * 1024)

static CachedGlyph *g_hash_table[CACHE_HASH_SIZE];
static CachedGlyph  g_lru_sentinel;
static int g_cache_count = 0, g_cache_memory = 0;
static int g_cache_inited = 0;   /* 哈希表与 LRU 哨兵只初始化一次 */

/* 诊断计数：msh fontstat 读取 */
volatile unsigned ft_stat_hits, ft_stat_misses;
volatile uint32_t ft_stat_rast_ticks;
volatile unsigned ft_dc_calls, ft_dc_pixels;
volatile uint32_t ft_dc_ticks;
volatile uint32_t ft_mutex_ticks, ft_wstr_ticks;

static int g_pixel_size;   /* 当前字号/字重/字体：字形缓存键的一部分（定义见下方字体状态区） */
static int g_bold_level;
static int g_face_id;

static inline uint32_t hash_key(uint32_t cp, uint32_t size, uint32_t bold, uint32_t face) {
    return (cp * 2654435761u ^ (size << 11) ^ (bold * 0x9E3779B9u) ^ (face * 0x85EBCA6Bu)) & CACHE_HASH_MASK;
}
static void lru_remove(CachedGlyph *g) { g->lru_prev->lru_next = g->lru_next; g->lru_next->lru_prev = g->lru_prev; }
static void lru_push_front(CachedGlyph *g) {
    g->lru_next = g_lru_sentinel.lru_next; g->lru_prev = &g_lru_sentinel;
    g_lru_sentinel.lru_next->lru_prev = g; g_lru_sentinel.lru_next = g;
}
static CachedGlyph *cache_lookup(uint32_t cp) {
    uint32_t h = hash_key(cp, g_pixel_size, g_bold_level, g_face_id); CachedGlyph *g = g_hash_table[h];
    while (g) {
        if (g->codepoint == cp && g->size == (uint16_t)g_pixel_size && g->bold == (uint8_t)g_bold_level && g->face == (uint8_t)g_face_id)
        { lru_remove(g); lru_push_front(g); return g; }
        g = g->hash_next;
    }
    return NULL;
}
static void cache_evict_one(void) {
    CachedGlyph *victim = g_lru_sentinel.lru_prev;
    if (victim == &g_lru_sentinel) return;
    lru_remove(victim);
    uint32_t h = hash_key(victim->codepoint, victim->size, victim->bold, victim->face);
    CachedGlyph **pp = &g_hash_table[h];
    while (*pp) { if (*pp == victim) { *pp = victim->hash_next; break; } pp = &(*pp)->hash_next; }
    int entry_size = sizeof(CachedGlyph);
    if (victim->bitmap_4bpp) { entry_size += ((victim->width + 1) / 2) * victim->height; epub_mem_free(victim->bitmap_4bpp); }
    epub_mem_free(victim); g_cache_count--; g_cache_memory -= entry_size;
}
static void cache_insert(CachedGlyph *g) {
    int bw = (g->width + 1) / 2, es = sizeof(CachedGlyph) + bw * g->height;
    while (g_cache_memory + es > CACHE_MAX_MEMORY && g_cache_count > 0) cache_evict_one();
    uint32_t h = hash_key(g->codepoint, g->size, g->bold, g->face); g->hash_next = g_hash_table[h]; g_hash_table[h] = g;
    lru_push_front(g); g_cache_count++; g_cache_memory += es;
}
static void cache_init_once(void) {
    if (g_cache_inited) return;
    memset(g_hash_table, 0, sizeof(g_hash_table));
    g_lru_sentinel.lru_next = &g_lru_sentinel; g_lru_sentinel.lru_prev = &g_lru_sentinel;
    g_cache_inited = 1;
}
static void cache_clear(void) {
    while (g_cache_count > 0) cache_evict_one();
    memset(g_hash_table, 0, sizeof(g_hash_table));
    g_lru_sentinel.lru_next = &g_lru_sentinel; g_lru_sentinel.lru_prev = &g_lru_sentinel;
}

/*==========================================================================
 * FreeType font state + mutex
 *========================================================================*/
static FT_Library g_ft_library = NULL;
static FT_Face    g_ft_face = NULL;      /* 当前活动字体（指向下面两者之一） */
static FT_Face    g_face_builtin = NULL; /* 内置字体：常驻，UI 使用 */
static FT_Face    g_face_user = NULL;    /* 用户字体：常驻，阅读页使用（换字体/USB 卸载时才释放） */
static char       g_user_path[160] = {0};
static int        g_face_id = 0;         /* 0=内置 1=用户 */
static int        g_font_valid = 0;
static int        g_pixel_size = 32;
static float      g_line_spacing = 1.2f;
static int        g_letter_spacing = 0;
static int g_text_bw = 0;   /* 1 = 文字只用纯黑白（不做抗锯齿） */
void epd_font_ft_set_bw(int on) { g_text_bw = on ? 1 : 0; }
static int        g_bold_level = 0;
static int g_ascent = 0, g_descent = 0, g_line_gap = 0;

static rt_mutex_t g_ft_mutex = RT_NULL;

static const long BOLD_WEIGHT_MAP[] = {400, 600, 700};

/*==========================================================================
 * CMap cache
 *========================================================================*/
#define CMAP_CACHE_SIZE  4096
#define CMAP_CACHE_MASK  (CMAP_CACHE_SIZE - 1)
#define CMAP_CACHE_EMPTY 0xFFFFFFFF

typedef struct { uint32_t codepoint; FT_UInt glyph_index; } CMapCacheEntry;
static CMapCacheEntry g_cmap_cache[CMAP_CACHE_SIZE];

static void adv_clear(void);
static void cmap_cache_clear(void) {
    for (int i = 0; i < CMAP_CACHE_SIZE; i++) g_cmap_cache[i].codepoint = CMAP_CACHE_EMPTY;
    adv_clear();
}
static FT_UInt cmap_cache_lookup_locked(uint32_t codepoint) {
    uint32_t idx = (codepoint ^ (codepoint >> 12)) & CMAP_CACHE_MASK;
    CMapCacheEntry *e = &g_cmap_cache[idx];
    if (e->codepoint == codepoint) return e->glyph_index;
    FT_UInt gi = FT_Get_Char_Index(g_ft_face, codepoint);
    e->codepoint = codepoint; e->glyph_index = gi;
    return gi;
}

/*==========================================================================
 * Advance cache
 * 排版测宽只需要 advance。以前为了取 advance 把每个字完整光栅化并读卡（约 3-8ms/字），
 * 现在只取字体单位下的 advance（一次很小的读取），按 (码点, 字体) 缓存；
 * 字号无关，换字号按 x_scale 换算。可变字体应用字重轴后 advance 会变，不走此缓存。
 *========================================================================*/
#define ADV_SIZE  4096
#define ADV_MASK  (ADV_SIZE - 1)
#define ADV_MISS  ((int32_t)0x7FFFFFFF)   /* 未缓存 */
#define ADV_NONE  (-1)                    /* 取不到，调用方退回光栅化路径 */

typedef struct { int has; int axis; long vmin, vmax, vdef; int num; } VarInfo;
static VarInfo g_var[2];
typedef struct { int32_t units; uint16_t face, pad; uint32_t cp; } AdvEntry;  /* cp 最后写，兼作有效标志 */
static AdvEntry *g_adv = NULL;

static void adv_clear(void) {
    if (!g_adv) {
        g_adv = (AdvEntry *)epub_mem_malloc(sizeof(AdvEntry) * ADV_SIZE);
        if (!g_adv) return;
    }
    memset(g_adv, 0, sizeof(AdvEntry) * ADV_SIZE);   /* cp=0 为空位 */
}
static inline uint32_t adv_hash(uint32_t cp) {
    return (cp * 2654435761u ^ (uint32_t)g_face_id * 0x9E3779B9u) & ADV_MASK;
}
/* 命中返回当前字号下的像素 advance，未命中返回 ADV_MISS。无需取锁。 */
static int32_t adv_peek(uint32_t cp) {
    if (!g_adv || !g_ft_face) return ADV_MISS;
    uint32_t h = adv_hash(cp);
    for (int i = 0; i < 8; i++) {
        const AdvEntry *e = &g_adv[(h + i) & ADV_MASK];
        if (e->cp == cp && e->face == (uint16_t)g_face_id) {
            if (e->units < 0) return ADV_NONE;
            return (int32_t)(FT_MulFix(e->units, g_ft_face->size->metrics.x_scale) >> 6);
        }
        if (e->cp == 0) break;
    }
    return ADV_MISS;
}
/* 调用方必须持有 g_ft_mutex */
static int adv_load_locked(uint32_t cp) {
    int32_t v = adv_peek(cp);
    if (v != ADV_MISS) return v;
    if (!g_adv || g_var[g_face_id].has || !g_ft_face) return ADV_NONE;
    FT_UInt gi = cmap_cache_lookup_locked(cp);
    if (gi == 0) return (cp == '?') ? 0 : adv_load_locked('?');
    FT_Fixed units = 0;
    if (FT_Get_Advance(g_ft_face, gi, FT_LOAD_NO_SCALE, &units) != 0) return ADV_NONE;

    uint32_t h = adv_hash(cp);
    AdvEntry *slot = NULL;
    for (int i = 0; i < 32; i++) {
        AdvEntry *e = &g_adv[(h + i) & ADV_MASK];
        if (e->cp == 0) { slot = e; break; }
        if (e->cp == cp && e->face == (uint16_t)g_face_id) return adv_peek(cp);
    }
    if (!slot) { adv_clear(); slot = &g_adv[h & ADV_MASK]; }
    slot->units = (int32_t)units; slot->face = (uint16_t)g_face_id; slot->pad = 0;
    slot->cp = cp;
    return (int32_t)(FT_MulFix((FT_Fixed)slot->units, g_ft_face->size->metrics.x_scale) >> 6);
}
/* 任意上下文：命中不加锁，未命中才取锁加载 */
static int glyph_advance(uint32_t cp) {
    int32_t v = adv_peek(cp);
    if (v != ADV_MISS) return v;
    if (!g_font_valid || !g_ft_face) return ADV_NONE;
    rt_mutex_take(g_ft_mutex, RT_WAITING_FOREVER);
    v = g_font_valid ? adv_load_locked(cp) : ADV_NONE;
    rt_mutex_release(g_ft_mutex);
    return v;
}

/*==========================================================================
 * Variable font / metrics / init helpers
 *========================================================================*/
/* 可变字体信息按字体分别缓存：检测要读字体文件，不能每次切换都做 */
static VarInfo g_var[2] = {{0},{0}};
static int g_var_detected[2] = {0,0};
static void detect_variable_font(void) {
    VarInfo *v = &g_var[g_face_id];
    v->has = 0; v->axis = -1; v->num = 0;
    if (!g_ft_face) return;
    if (!FT_HAS_MULTIPLE_MASTERS(g_ft_face)) return;
    FT_MM_Var *mm_var = NULL;
    if (FT_Get_MM_Var(g_ft_face, &mm_var) != 0 || !mm_var) return;
    v->num = (int)mm_var->num_axis;
    for (unsigned int i = 0; i < mm_var->num_axis; i++) {
        if (mm_var->axis[i].tag == FT_MAKE_TAG('w','g','h','t')) {
            v->has = 1; v->axis = (int)i;
            v->vmin = mm_var->axis[i].minimum >> 16;
            v->vmax = mm_var->axis[i].maximum >> 16;
            v->vdef = mm_var->axis[i].def >> 16;
            break;
        }
    }
    FT_Done_MM_Var(g_ft_library, mm_var);
}
static void apply_variable_weight(long wv) {
    VarInfo *v = &g_var[g_face_id];
    if (!v->has || !g_ft_face || v->axis < 0) return;
    if (wv < v->vmin) wv = v->vmin; if (wv > v->vmax) wv = v->vmax;
    FT_Fixed coords[8]; if (v->num > 8) return;
    FT_Get_Var_Design_Coordinates(g_ft_face, v->num, coords);
    coords[v->axis] = wv << 16;
    if (FT_Set_Var_Design_Coordinates(g_ft_face, v->num, coords))
        ulog_e(LOG_TAG, "FT_Set_Var_Design_Coordinates failed");
}
static void recalc_metrics(void) {
    if (!g_font_valid || !g_ft_face) return;
    FT_Set_Pixel_Sizes(g_ft_face, 0, g_pixel_size);
    g_ascent = (int)(g_ft_face->size->metrics.ascender >> 6);
    g_descent = (int)(g_ft_face->size->metrics.descender >> 6);
    g_line_gap = (int)((g_ft_face->size->metrics.height >> 6) - g_ascent + g_descent);
}
static void ensure_library(void) {
    if (!g_ft_library)
        if (FT_Init_FreeType(&g_ft_library)) { ulog_e(LOG_TAG, "FT_Init failed"); g_ft_library = NULL; }
}
static void ensure_mutex(void) {
    if (g_ft_mutex == RT_NULL) g_ft_mutex = rt_mutex_create("ft_mtx", RT_IPC_FLAG_PRIO);
}
static void post_init(void) {
    if (!g_var_detected[g_face_id]) { detect_variable_font(); g_var_detected[g_face_id] = 1; }
    if (g_var[g_face_id].has && g_bold_level > 0) apply_variable_weight(BOLD_WEIGHT_MAP[g_bold_level]);
    recalc_metrics();
}

/*==========================================================================
 * Public init / deinit / setters
 *========================================================================*/
/* 两个字体常驻：切换只是换一下“当前字体”指针并重算度量，不释放、不清字形缓存。
 * 以前每次进阅读页都重新打开 25MB 字体并清空缓存（约 0.7s + 所有字重新读卡）。 */
int epd_font_ft_init(const uint8_t *ttf_data, int ttf_size, int pixel_size) {
    if (!ttf_data || ttf_size <= 0) return -1;
    epd_font_ft_preheat_stop(); ensure_library(); if (!g_ft_library) return -1; ensure_mutex();
    rt_mutex_take(g_ft_mutex, RT_WAITING_FOREVER);
    if (!g_face_builtin) {
        if (FT_New_Memory_Face(g_ft_library, ttf_data, ttf_size, 0, &g_face_builtin)) {
            ulog_e(LOG_TAG, "FT_New_Memory_Face failed"); rt_mutex_release(g_ft_mutex); return -1; }
    }
    g_ft_face = g_face_builtin; g_face_id = 0; g_font_valid = 1; g_pixel_size = pixel_size;
    cache_init_once(); cmap_cache_clear(); post_init();
    rt_mutex_release(g_ft_mutex);
    ulog_i(LOG_TAG, "Font ready (memory): size=%d ascent=%d descent=%d var_weight=%d", g_pixel_size, g_ascent, g_descent, g_var[0].has);
    return 0;
}
int epd_font_ft_init_from_file(const char *path, int pixel_size) {
    if (!path) return -1;
    epd_font_ft_preheat_stop(); ensure_library(); if (!g_ft_library) return -1; ensure_mutex();
    rt_mutex_take(g_ft_mutex, RT_WAITING_FOREVER);
    if (!g_face_user || strncmp(path, g_user_path, sizeof(g_user_path) - 1) != 0) {
        /* 换了另一个字体文件：释放旧的，并清掉旧字体的字形 */
        if (g_face_user) { FT_Done_Face(g_face_user); g_face_user = NULL; }
        cache_clear();
        FT_Error ferr = FT_New_Face(g_ft_library, path, 0, &g_face_user);
        if (ferr) {
            ulog_e(LOG_TAG, "FT_New_Face failed: %s (err=%d)", path, (int)ferr);
            g_user_path[0] = 0; g_var_detected[1] = 0;
            rt_mutex_release(g_ft_mutex); return -1;
        }
        strncpy(g_user_path, path, sizeof(g_user_path) - 1); g_user_path[sizeof(g_user_path) - 1] = 0;
        g_var_detected[1] = 0;
    }
    g_ft_face = g_face_user; g_face_id = 1; g_font_valid = 1; g_pixel_size = pixel_size;
    cache_init_once(); cmap_cache_clear(); post_init();
    rt_mutex_release(g_ft_mutex);
    ulog_i(LOG_TAG, "Font ready (file): size=%d ascent=%d descent=%d var_weight=%d", g_pixel_size, g_ascent, g_descent, g_var[1].has);
    return 0;
}
void epd_font_ft_deinit(void) {
    epd_font_ft_preheat_stop(); ensure_mutex();
    rt_mutex_take(g_ft_mutex, RT_WAITING_FOREVER);
    cache_clear(); cmap_cache_clear();
    if (g_face_builtin) { FT_Done_Face(g_face_builtin); g_face_builtin = NULL; }
    if (g_face_user) { FT_Done_Face(g_face_user); g_face_user = NULL; }
    g_ft_face = NULL; g_face_id = 0; g_user_path[0] = 0;
    g_var_detected[0] = g_var_detected[1] = 0; g_var[0].has = g_var[1].has = 0;
    g_font_valid = 0;
    rt_mutex_release(g_ft_mutex);
}
void epd_font_ft_set_size(int pixel_size) {
    if (pixel_size == g_pixel_size) return;
    /* 不再 preheat_stop：字形按字号共存，无需停线程；以前每次改字号至少睡 10ms，
     * 一帧 UI 切 5-10 次字号，是界面卡顿的主因。 */
    ensure_mutex();
    rt_mutex_take(g_ft_mutex, RT_WAITING_FOREVER);
    g_pixel_size = pixel_size; recalc_metrics();   /* 不清缓存：字形按字号共存 */
    rt_mutex_release(g_ft_mutex);
}
int  epd_font_ft_get_size(void) { return g_pixel_size; }
void epd_font_ft_set_line_spacing(float s) { g_line_spacing = s; }
void epd_font_ft_set_letter_spacing(int px) { g_letter_spacing = px < 0 ? 0 : px; }
int  epd_font_ft_get_letter_spacing(void) { return g_letter_spacing; }
void epd_font_ft_set_bold(int level) {
    if (level < 0) level = 0; if (level > 2) level = 2;
    if (level == g_bold_level) return;
    ensure_mutex();
    rt_mutex_take(g_ft_mutex, RT_WAITING_FOREVER);
    g_bold_level = level;   /* 不清缓存：字形键含字重 */
    if (g_var[g_face_id].has) { apply_variable_weight(BOLD_WEIGHT_MAP[level]); recalc_metrics(); adv_clear(); }
    rt_mutex_release(g_ft_mutex);
}
int  epd_font_ft_get_bold(void)           { return g_bold_level; }
int  epd_font_ft_is_variable_weight(void) { return g_var[g_face_id].has; }
int  epd_font_ft_get_ascent(void)         { return g_ascent; }
int  epd_font_ft_get_descent(void)        { return g_descent; }
int  epd_font_ft_get_line_height(void)    { return (int)((g_ascent - g_descent + g_line_gap) * g_line_spacing); }
int  epd_font_ft_cache_count(void)        { return g_cache_count; }
int  epd_font_ft_cache_memory(void)       { return g_cache_memory; }
void epd_font_ft_cache_clear(void)        {
    epd_font_ft_preheat_stop(); ensure_mutex();
    rt_mutex_take(g_ft_mutex, RT_WAITING_FOREVER);
    cache_clear(); cmap_cache_clear();
    rt_mutex_release(g_ft_mutex);
}

/*==========================================================================
 * rasterize_glyph — 线程安全版本
 *
 * 所有路径都加锁：cache_lookup 修改 LRU 链表指针，不是线程安全的。
 * 【契约（P0-2）】成功返回 cg 时仍持有 g_ft_mutex，调用方用完字形后
 * 必须 rt_mutex_release(g_ft_mutex)；返回 NULL 时不持锁。
 * 这样 cache_clear/LRU 逐出无法释放正在被绘制/测宽使用的 glyph。
 * 互斥锁开销约 1-2us（RT-Thread priority inheritance mutex），
 * 相比 TF 卡 I/O 的 2-10ms 和缓存命中的 memcpy 可忽略不计。
 *========================================================================*/
static CachedGlyph *rasterize_glyph(uint32_t codepoint) {
    if (!g_font_valid || !g_ft_face) return NULL;

    const rt_tick_t t_mtx0 = rt_tick_get();
    rt_mutex_take(g_ft_mutex, RT_WAITING_FOREVER);
    ft_mutex_ticks += rt_tick_get() - t_mtx0;

    /* 取锁后复查：init/deinit 可能在等锁期间换掉/销毁 face */
    if (!g_font_valid || !g_ft_face) { rt_mutex_release(g_ft_mutex); return NULL; }

    /* 缓存命中 — 加锁后查找，保护 LRU 链表操作；持锁返回 */
    CachedGlyph *cached = cache_lookup(codepoint);
    if (cached) {
        ft_stat_hits++;
        return cached;
    }
    ft_stat_misses++;
    const rt_tick_t t_rast0 = rt_tick_get();

    /* 缓存未命中 — FreeType 加载 + 渲染 + 存入缓存 */
    FT_UInt gi = cmap_cache_lookup_locked(codepoint);
    if (gi == 0 && codepoint != '?') gi = cmap_cache_lookup_locked('?');
    if (FT_Load_Glyph(g_ft_face, gi, FT_LOAD_DEFAULT) != 0) {
        rt_mutex_release(g_ft_mutex); return NULL;
    }

    if (g_bold_level > 0 && !g_var[g_face_id].has &&
        g_ft_face->glyph->format == FT_GLYPH_FORMAT_OUTLINE) {
        static const int EMBOLDEN_STRENGTH[] = {0, 1, 2};
        FT_Pos strength = (FT_Pos)(g_ft_face->size->metrics.y_ppem * EMBOLDEN_STRENGTH[g_bold_level]);
        FT_Outline_Embolden(&g_ft_face->glyph->outline, strength);
    }

    if (FT_Render_Glyph(g_ft_face->glyph, FT_RENDER_MODE_NORMAL) != 0) {
        rt_mutex_release(g_ft_mutex); return NULL;
    }

    FT_GlyphSlot slot = g_ft_face->glyph;
    int w = slot->bitmap.width, h = slot->bitmap.rows;

    CachedGlyph *g = (CachedGlyph *)epub_mem_malloc(sizeof(CachedGlyph));
    if (!g) {
        rt_kprintf("[FONT] malloc CachedGlyph FAILED cp=0x%04X heap=%d\n", codepoint, heap_free_size());
        rt_mutex_release(g_ft_mutex); return NULL;
    }
    memset(g, 0, sizeof(*g));
    g->codepoint = codepoint; g->width = (w > 255) ? 255 : w; g->height = (h > 255) ? 255 : h;
    g->size = (uint16_t)g_pixel_size; g->bold = (uint8_t)g_bold_level; g->face = (uint8_t)g_face_id;
    g->advance_x = (uint8_t)(slot->advance.x >> 6); g->left = slot->bitmap_left; g->top = slot->bitmap_top;
    /* 与排版测宽用同一个 advance，保证“量出来的宽度 = 画出来的宽度” */
    int32_t adv = adv_load_locked(codepoint);
    if (adv >= 0 && adv < 255) g->advance_x = (uint8_t)adv;

    if (w > 0 && h > 0) {
        int bw = (w + 1) / 2;
        g->bitmap_4bpp = (uint8_t *)epub_mem_malloc(bw * h);
        if (!g->bitmap_4bpp) {
            rt_kprintf("[FONT] malloc bitmap FAILED cp=0x%04X size=%d heap=%d\n", codepoint, bw*h, heap_free_size());
            epub_mem_free(g); rt_mutex_release(g_ft_mutex); return NULL;
        }
        memset(g->bitmap_4bpp, 0, bw * h);
        for (int y = 0; y < h; y++) {
            const uint8_t *src_row = slot->bitmap.buffer + y * slot->bitmap.pitch;
            for (int x = 0; x < w; x++) {
                uint8_t v4 = src_row[x] >> 4;
                if (x & 1) g->bitmap_4bpp[y*bw + x/2] |= (v4 << 4);
                else       g->bitmap_4bpp[y*bw + x/2]  = v4;
            }
        }
    }
    cache_insert(g);
    ft_stat_rast_ticks += rt_tick_get() - t_rast0;
    /* 持锁返回：调用方用完字形后释放（见函数头契约） */
    return g;
}

/*==========================================================================
 * EpdFont compatibility + draw_char + get_char_bounds
 *========================================================================*/
static EpdGlyph g_tmp_glyph;

const EpdGlyph *epd_get_glyph(const EpdFont *font, uint32_t code_point) {
    (void)font;
    CachedGlyph *cg = rasterize_glyph(code_point);
    if (!cg) return NULL;
    g_tmp_glyph.width = cg->width; g_tmp_glyph.height = cg->height;
    g_tmp_glyph.advance_x = cg->advance_x; g_tmp_glyph.left = cg->left; g_tmp_glyph.top = cg->top;
    g_tmp_glyph.compressed_size = 0; g_tmp_glyph.data_offset = 0;
    rt_mutex_release(g_ft_mutex);   /* 拷贝完成后释放（P0-2） */
    return &g_tmp_glyph;
}

EpdFontProperties epd_font_properties_default(void) {
    EpdFontProperties props = { .fg_color = 0, .bg_color = 15, .fallback_glyph = 0, .flags = EPD_DRAW_ALIGN_LEFT };
    return props;
}

static inline int imin(int a, int b) { return a < b ? a : b; }
static inline int imax(int a, int b) { return a > b ? a : b; }

/* 竖屏(EPD_ROT_INVERTED_PORTRAIT)下屏幕的一列 x 在帧缓冲里是连续的一段字节。
 * 按列整字节写（相邻两行 y 合成一个字节），取代逐像素 读-改-写。 */
static inline int glyph_cov(const uint8_t *bitmap, int bw, int x, int y) {
    uint8_t b = bitmap[y * bw + (x >> 1)];
    int c = (x & 1) ? (b >> 4) : (b & 0x0F);
    if (g_text_bw) return c >= 8 ? 15 : 0;   /* 纯黑白：覆盖率过半才算笔画 */
    /* Anti-aliased UI text, styled like the reader body text (which reads crisp on this
     * panel): coverage is gamma-lifted so edges are darker, and the darkest edge steps
     * (gray levels 4..1, which develop too light here) are drawn solid black. */
    static const uint8_t lift[16] = {0, 4, 5, 7, 8, 9, 9, 10, 11, 12, 12, 15, 15, 15, 15, 15};
    return lift[c];
    /* Gray coverage 11..14 maps to gray levels 4..1, which develop too light on this panel
     * and thin the strokes on pages refreshed with the gray waveform. Draw them solid black. */
    return c >= 11 ? 15 : c;
}
/* 写一个半字节（屏幕行 v 处的像素），另一侧保持不变 */
static inline void nib_put(uint8_t *col, int v, int c, const uint8_t *lut) {
    uint8_t *p = &col[v >> 1];
    *p = (v & 1) ? (uint8_t)((*p & 0x0F) | (lut[c] << 4)) : (uint8_t)((*p & 0xF0) | lut[c]);
}
static void blit_glyph_columns(const uint8_t *bitmap, int w, int h, int bw, int sx0, int sy0,
                               const uint8_t *lut, uint8_t *fb, unsigned *px) {
    const int stride = EPD_WIDTH / 2;
    for (int xx = 0; xx < w; xx++) {
        int ux = sx0 + xx;
        if (ux < 0 || ux >= EPD_HEIGHT) continue;
        uint8_t *col = fb + (size_t)(EPD_HEIGHT - 1 - ux) * stride;
        int y = 0, uy = sy0;
        if (uy < 0) { y = -uy; uy = 0; }
        for (; y < h && uy < EPD_WIDTH; y++, uy++) {
            int c0 = glyph_cov(bitmap, bw, xx, y);
            int c1 = (uy + 1 < EPD_WIDTH && y + 1 < h) ? glyph_cov(bitmap, bw, xx, y + 1) : 0;
            int has1 = (uy + 1 < EPD_WIDTH && y + 1 < h);
            if (!c0 && (!has1 || !c1)) continue;                       /* 都未被覆盖：保持原样 */
            if (!(uy & 1) && c0 && has1 && c1) {                      /* 字节对齐且两像素都有覆盖：整字节直写 */
                col[uy >> 1] = (uint8_t)(lut[c0] | (lut[c1] << 4));
                y++; uy++; *px += 2;
                continue;
            }
            if (c0) { nib_put(col, uy, c0, lut); *px += 1; }
            if (has1 && c1) { nib_put(col, uy + 1, c1, lut); *px += 1; }
            if (c0 && has1) { y++; uy++; }   /* 两个位置都已处理 */
        }
    }
}

static enum EpdDrawError draw_char(uint8_t *buffer, int *cursor_x, int cursor_y, uint32_t cp, const EpdFontProperties *props) {
    CachedGlyph *cg = rasterize_glyph(cp);
    if (!cg && props->fallback_glyph) cg = rasterize_glyph(props->fallback_glyph);
    if (!cg) return EPD_DRAW_GLYPH_FALLBACK_FAILED;
    uint8_t width = cg->width, height = cg->height;
    int left = cg->left, byte_width = (width + 1) / 2;
    const uint8_t *bitmap = cg->bitmap_4bpp;
    uint8_t color_lut[16];
    for (int c = 0; c < 16; c++) { int diff = (int)props->fg_color - (int)props->bg_color; color_lut[c] = imax(0, imin(15, props->bg_color + c * diff / 15)); }
    bool bg_needed = props->flags & EPD_DRAW_BACKGROUND;
    if (bitmap) {
        const rt_tick_t t_dc0 = rt_tick_get();
        unsigned px = 0;
        if (!bg_needed && epd_get_rotation() == EPD_ROT_INVERTED_PORTRAIT) {
            blit_glyph_columns(bitmap, width, height, byte_width, *cursor_x + left, cursor_y - cg->top,
                               color_lut, buffer, &px);
        } else for (int y = 0; y < height; y++) {
            int yy = cursor_y - cg->top + y, start_pos = *cursor_x + left, x = imax(0, -start_pos);
            for (int xx = start_pos + x; xx < start_pos + width; xx++) {
                uint8_t bm = bitmap[y * byte_width + x / 2]; bm = (x & 1) ? (bm >> 4) : (bm & 0xF);
                if (bg_needed || bm) { epd_draw_pixel(xx, yy, color_lut[bm] << 4, buffer); px++; }
                x++;
            }
        }
        ft_dc_calls++; ft_dc_pixels += px; ft_dc_ticks += rt_tick_get() - t_dc0;
    }
    int32_t adv = adv_load_locked(cp);
    *cursor_x += (int)(adv >= 0 ? adv : cg->advance_x) + g_letter_spacing;
    rt_mutex_release(g_ft_mutex);   /* 字形使用全程持锁，绘制完成后释放（P0-2） */
    return EPD_DRAW_SUCCESS;
}

static void get_char_bounds(uint32_t cp, int *x, int *y, int *minx, int *miny, int *maxx, int *maxy, const EpdFontProperties *props) {
    /* 快速路径：只要 advance，不光栅化（排版每行每字都走这里） */
    if (!(props->flags & EPD_DRAW_BACKGROUND)) {
        int adv = glyph_advance(cp);
        if (adv >= 0) {
            int x2 = *x + adv;
            if (*x < *minx) *minx = *x;
            if (x2 > *maxx) *maxx = x2;
            *miny = imin(*miny, *y - g_ascent); *maxy = imax(*maxy, *y - g_descent);
            *x = x2 + g_letter_spacing;
            return;
        }
    }
    CachedGlyph *cg = rasterize_glyph(cp);
    if (!cg && props->fallback_glyph) cg = rasterize_glyph(props->fallback_glyph);
    if (!cg) return;
    int x1 = *x + cg->left, y1 = *y + (-(int)cg->top), x2 = x1 + cg->width, y2 = y1 + cg->height;
    if (props->flags & EPD_DRAW_BACKGROUND) {
        *minx = imin(*x, imin(*minx, x1)); *maxx = imax(imax(*x + cg->advance_x, x2), *maxx);
        *miny = imin(*y - g_ascent, imin(*miny, y1)); *maxy = imax(*y - g_descent, imax(*maxy, y2));
    } else {
        if (x1 < *minx) *minx = x1; if (y1 < *miny) *miny = y1;
        if (x2 > *maxx) *maxx = x2; if (y2 > *maxy) *maxy = y2;
    }
    *x += cg->advance_x + g_letter_spacing;
    rt_mutex_release(g_ft_mutex);   /* 测宽完成后释放（P0-2） */
}

/*==========================================================================
 * Public string API
 *========================================================================*/
void epd_get_text_bounds(const EpdFont *font, const char *string, const int *x, const int *y,
                         int *x1, int *y1, int *w, int *h, const EpdFontProperties *properties) {
    (void)font; assert(properties != NULL);
    if (*string == '\0') { *w = 0; *h = 0; *y1 = *y; *x1 = *x; return; }
    int minx = 100000, miny = 100000, maxx = -1, maxy = -1, temp_x = *x, temp_y = *y;
    uint32_t c; while ((c = next_cp((const uint8_t **)&string))) get_char_bounds(c, &temp_x, &temp_y, &minx, &miny, &maxx, &maxy, properties);
    *x1 = imin(*x, minx); *w = maxx - *x1; *y1 = miny; *h = maxy - miny;
}

int epd_get_fixed_width_words(const EpdFont *font, const char *string, const char **end_text, unsigned int fixed_width, const EpdFontProperties *properties) {
    (void)font; assert(properties != NULL);
    if (*string == '\0' || fixed_width == 0) { *end_text = string; return 0; }
    char *volatile temp_string = (char *)string; const char *last_word_end = temp_string; int last_word_width = 0;
    int minx = 100000, miny = 100000, maxx = -1, maxy = -1, temp_x = 0, temp_y = 0;
    uint32_t c, prev = 0;
    const char *prev_end = temp_string;
    int prev_width = 0;
    while ((c = next_cp((const uint8_t **)&temp_string))) {
        /* 只在合法位置断行：行首不能是收尾标点，行尾不能留开引号/开括号 */
        if (lb_can_break_between(prev, c)) { last_word_end = prev_end; last_word_width = prev_width; }
        get_char_bounds(c, &temp_x, &temp_y, &minx, &miny, &maxx, &maxy, properties);
        if ((maxx - minx) > (int)fixed_width) {
            /* 行尾标点悬挂：满行后第一个越界的 ，。、 留在本行，右边缘保持齐平 */
            if (lb_hangable(c) && prev_width > 0 && prev_width <= (int)fixed_width) {
                last_word_end = temp_string; last_word_width = maxx - minx;
                prev_end = temp_string; prev_width = maxx - minx; prev = c;
                continue;
            }
            break;
        }
        prev_end = temp_string; prev_width = maxx - minx; prev = c;
    }
    if ((maxx - minx) > (int)fixed_width) {
        if (last_word_width != 0) { *end_text = last_word_end; return last_word_width; }
        else { *end_text = temp_string; return fixed_width; }
    } else { *end_text = temp_string; return maxx - minx; }
}

static char *my_strsep(char **stringp, const char *delim) {
    char *s = *stringp, *p = NULL;
    if (s && *s && (p = strpbrk(s, delim))) *p++ = 0;
    *stringp = p; return s;
}

static enum EpdDrawError epd_write_line(const char *string, int *cursor_x, int *cursor_y, uint8_t *framebuffer, const EpdFontProperties *properties) {
    if (*string == '\0') return EPD_DRAW_SUCCESS;
    assert(properties != NULL);
    EpdFontProperties props = *properties;
    enum EpdFontFlags alignment_mask = EPD_DRAW_ALIGN_LEFT | EPD_DRAW_ALIGN_RIGHT | EPD_DRAW_ALIGN_CENTER;
    enum EpdFontFlags alignment = props.flags & alignment_mask;
    if ((alignment & (alignment - 1)) != 0) return EPD_DRAW_INVALID_FONT_FLAGS;
    int x1=0,y1=0,w=0,h=0,tmp_x=*cursor_x,tmp_y=*cursor_y;
    epd_get_text_bounds(NULL, string, &tmp_x, &tmp_y, &x1, &y1, &w, &h, &props);
    if (w < 0 || h < 0) return EPD_DRAW_NO_DRAWABLE_CHARACTERS;
    int local_x=*cursor_x, local_y=*cursor_y, x_init=local_x, y_init=local_y;
    switch (alignment) { case EPD_DRAW_ALIGN_CENTER: local_x -= w/2; break; case EPD_DRAW_ALIGN_RIGHT: local_x -= w; break; default: break; }
    if (props.flags & EPD_DRAW_BACKGROUND) { uint8_t bg = props.bg_color; for (int l = local_y - g_ascent; l < local_y - g_descent; l++) epd_draw_hline(local_x, l, w, bg << 4, framebuffer); }
    enum EpdDrawError err = EPD_DRAW_SUCCESS; uint32_t c;
    while ((c = next_cp((const uint8_t **)&string))) err |= draw_char(framebuffer, &local_x, local_y, c, &props);
    *cursor_x += local_x - x_init; *cursor_y += local_y - y_init;
    return err;
}

enum EpdDrawError epd_write_default(const EpdFont *font, const char *string, int *cursor_x, int *cursor_y, uint8_t *framebuffer) {
    const EpdFontProperties props = epd_font_properties_default();
    return epd_write_string(font, string, cursor_x, cursor_y, framebuffer, &props);
}

enum EpdDrawError epd_write_string(const EpdFont *font, const char *string, int *cursor_x, int *cursor_y, uint8_t *framebuffer, const EpdFontProperties *properties) {
    (void)font;
    if (string == NULL) { ulog_e(LOG_TAG, "NULL string!"); return EPD_DRAW_STRING_INVALID; }
    const rt_tick_t t_ws0 = rt_tick_get();
    char *tofree = rt_strdup(string);
    if (!tofree) { ulog_e(LOG_TAG, "strdup failed!"); return EPD_DRAW_FAILED_ALLOC; }
    char *newstring = tofree; char *token; enum EpdDrawError err = EPD_DRAW_SUCCESS;
    int line_start = *cursor_x, line_h = epd_font_ft_get_line_height();
    while ((token = my_strsep(&newstring, "\n")) != NULL) { *cursor_x = line_start; err |= epd_write_line(token, cursor_x, cursor_y, framebuffer, properties); *cursor_y += line_h; }
    rt_free(tofree);
    ft_wstr_ticks += rt_tick_get() - t_ws0;
    return err;
}

/*==========================================================================
 * Built-in font + blocking preheat
 *========================================================================*/
#include "kiiko_board_config.h"
#if !KIIKO_FONT_EXTERNAL
extern const uint8_t epub_ttf_data[];
extern const int epub_ttf_data_size;
#endif
extern const uint8_t epub_serif_ttf_data[];
extern const int epub_serif_ttf_data_size;

/* 内置界面字体 = 系统默认字体（思源宋体裁剪版）。 */
int epd_font_ft_init_builtin(int pixel_size) {
    ulog_i(LOG_TAG, "Loading built-in serif TTF font (%d bytes)", epub_serif_ttf_data_size);
    return epd_font_ft_init(epub_serif_ttf_data, epub_serif_ttf_data_size, pixel_size);
}

/* 书籍原版字体（思源黑体），仅在字体管理器明确选中时使用。 */
int epd_font_ft_init_builtin_sans(int pixel_size) {
#if KIIKO_FONT_EXTERNAL
    /* 外置黑体：从 NAND assets 文件加载（FreeType 按需读盘，不占 PSRAM），
     * 文件缺失/损坏回退内嵌宋体，界面与阅读始终有字可用。 */
    if (epd_font_ft_init_from_file(KIIKO_SANS_ASSET_PATH, pixel_size) == 0)
        return 0;
    ulog_w(LOG_TAG, "sans asset unavailable, fallback to serif");
    return epd_font_ft_init_builtin(pixel_size);
#else
    ulog_i(LOG_TAG, "Loading built-in sans TTF font (%d bytes)", epub_ttf_data_size);
    return epd_font_ft_init(epub_ttf_data, epub_ttf_data_size, pixel_size);
#endif
}

void epd_font_ft_preheat(const char *text) {
    if (!text || !g_font_valid) return;
    const uint8_t *p = (const uint8_t *)text;
    uint32_t cp; int total = 0, old_count = g_cache_count;
    while ((cp = next_cp(&p)) != 0) {
        CachedGlyph *cg = rasterize_glyph(cp);
        if (cg) rt_mutex_release(g_ft_mutex);   /* 只为填缓存，立即释放 */
        total++;
    }
    ulog_i(LOG_TAG, "Preheat: %d chars, %d new glyphs, total=%d (%d KB)",
           total, g_cache_count - old_count, g_cache_count, g_cache_memory / 1024);
}

/*==========================================================================
 * Async preheat — 后台线程扫字填缓存
 *========================================================================*/
static rt_thread_t g_preheat_thread = RT_NULL;
static volatile int g_preheat_stop = 0;
static volatile int g_preheat_running = 0;
static volatile int g_ft_fg_drawing = 0;   /* 前台正在绘制文字：预热线程暂停 */

void epd_font_ft_fg_drawing(int on) { g_ft_fg_drawing = on; }

static void preheat_thread_entry(void *param)
{
    /* 文本缓冲由线程独占：退出时自行释放。stop 超时后也不碰这块内存，
     * 避免旧版“超时即 free”造成的 UAF / 双重释放。 */
    char *text = (char *)param;
    const uint8_t *p = (const uint8_t *)text;
    uint32_t cp;
    int total = 0, old_count = g_cache_count;
    /* 预热的是启动时刻的 字体/字号/字重。UI 画小字时会临时改全局字号，
     * 状态不一致时只等待，不把正文的字用 UI 字号光栅化。 */
    const int face0 = g_face_id, size0 = g_pixel_size, bold0 = g_bold_level;
    int wait_ms = 0;

    ulog_i(LOG_TAG, "Async preheat started");

    while ((cp = next_cp(&p)) != 0) {
        if (g_preheat_stop) {
            ulog_i(LOG_TAG, "Async preheat stopped early at %d chars", total);
            break;
        }
        if (g_ft_fg_drawing) {
            /* 前台正在画字：预热的每个字都要持锁读卡约 5ms，继续跑会让前台每画一个字
             * 都等在锁上（实测约 1ms/字）。这里只等待，让前台整帧最多等一个字。 */
            rt_thread_delay(2);
            p -= 1;
            while ((*p & 0xC0) == 0x80) p--;
            continue;
        }
        if (g_face_id != face0 || g_pixel_size != size0 || g_bold_level != bold0) {
            rt_thread_delay(5); wait_ms += 5;
            if (wait_ms > 3000) break;
            p -= 1;   /* 下一轮重新读同一个字符：回退到该 UTF-8 序列起点 */
            while ((*p & 0xC0) == 0x80) p--;
            continue;
        }
        wait_ms = 0;
        CachedGlyph *cg = rasterize_glyph(cp);
        if (cg) rt_mutex_release(g_ft_mutex);   /* 只为填缓存，立即释放 */
        total++;
        /* 每个字后让出一次：预热线程在等排版线程让出 CPU 时只会在它做 I/O 的间隙拿到锁，
         * 不让出的话排版线程每次取锁都可能等预热做完一个含读卡的字形（数 ms）。 */
        rt_thread_delay(1);
    }

    ulog_i(LOG_TAG, "Async preheat done: %d chars, %d new glyphs, total=%d (%d KB)",
           total, g_cache_count - old_count, g_cache_count, g_cache_memory / 1024);

    rt_free(text);
    g_preheat_running = 0;
}

void epd_font_ft_preheat_async(const char *text)
{
    if (!text || !g_font_valid) return;
    epd_font_ft_preheat_stop();
    /* 上一轮超时仍未退出时不再启动新预热：预热只是缓存优化，跳过即可，
     * 避免两个预热线程互相干扰停止标志。 */
    if (g_preheat_running) { ulog_w(LOG_TAG, "Async preheat: previous still running, skip"); return; }

    int len = strlen(text);
    char *copy = (char *)rt_malloc(len + 1);
    if (!copy) { ulog_e(LOG_TAG, "Async preheat: malloc failed (%d)", len+1); return; }
    memcpy(copy, text, len + 1);
    g_preheat_stop = 0;

    g_preheat_thread = rt_thread_create("ft_pre", preheat_thread_entry, copy,
                                         16384, 25, 10);
    if (g_preheat_thread) {
        g_preheat_running = 1;   /* 创建即 running：消除 startup 前 stop 误判已退出的窗口 */
        rt_thread_startup(g_preheat_thread);
        ulog_i(LOG_TAG, "Async preheat thread started (%d bytes)", len);
    } else {
        ulog_e(LOG_TAG, "Failed to create preheat thread");
        rt_free(copy);
    }
}

void epd_font_ft_preheat_stop(void)
{
    if (!g_preheat_running && g_preheat_thread == RT_NULL) return;
    g_preheat_stop = 1;
    if (g_preheat_thread != RT_NULL) {
        for (int i = 0; i < 500 && g_preheat_running; i++)
            rt_thread_delay(rt_tick_from_millisecond(10));
        /* 超时不释放任何内存：线程仍持有文本缓冲，会在退出时自行释放。
         * stop 标志保持 1，线程恢复执行后立即退出；期间不启动新预热。 */
        if (g_preheat_running) ulog_e(LOG_TAG, "Preheat thread did not exit in 5s, detached");
        g_preheat_thread = RT_NULL;
    }
}

int epd_font_ft_preheat_is_running(void) { return g_preheat_running; }
/*==========================================================================
 * 诊断：打印单个字形的 4bpp 覆盖率直方图与点阵（msh ftglyph）
 *========================================================================*/
void epd_font_ft_debug_glyph(uint32_t codepoint)
{
    CachedGlyph *cg = rasterize_glyph(codepoint);
    uint32_t hist[16] = {0};
    int x, y;

    if (!cg) {
        rt_kprintf("ftglyph U+%04X: no glyph (font_valid=%d)\n",
                   (unsigned)codepoint, g_font_valid);
        return;
    }
    if (cg->bitmap_4bpp) {
        int bw = (cg->width + 1) / 2;
        for (y = 0; y < cg->height; y++) {
            for (x = 0; x < cg->width; x++) {
                uint8_t b = cg->bitmap_4bpp[y * bw + x / 2];
                hist[(x & 1) ? (b >> 4) : (b & 0x0F)]++;
            }
        }
    }
    rt_kprintf("ftglyph U+%04X w=%d h=%d adv=%d left=%d top=%d\n",
               (unsigned)codepoint, cg->width, cg->height,
               cg->advance_x, cg->left, cg->top);
    rt_kprintf(" hist:");
    for (x = 0; x < 16; x++)
        rt_kprintf(" %d=%u", x, (unsigned)hist[x]);
    rt_kprintf("\n");

    if (cg->bitmap_4bpp && cg->width <= 40 && cg->height <= 48) {
        int bw = (cg->width + 1) / 2;
        for (y = 0; y < cg->height; y++) {
            rt_kprintf("  ");
            for (x = 0; x < cg->width; x++) {
                uint8_t b = cg->bitmap_4bpp[y * bw + x / 2];
                uint8_t v = (x & 1) ? (b >> 4) : (b & 0x0F);
                rt_kprintf("%X", v);
            }
            rt_kprintf("\n");
        }
    }
    rt_mutex_release(g_ft_mutex);   /* 诊断读取全程持锁（P0-2） */
}

/*==========================================================================
 * msh fontstat — 字形缓存命中/光栅化耗时诊断
 *========================================================================*/
#include <finsh.h>
static int fontstat(int argc, char **argv)
{
    (void)argc; (void)argv;
    rt_kprintf("font: size=%d bold=%d cache=%d (%dKB) hits=%u miss=%u rast=%ums\n",
               g_pixel_size, g_bold_level, g_cache_count, g_cache_memory / 1024,
               ft_stat_hits, ft_stat_misses, (unsigned)ft_stat_rast_ticks);
    rt_kprintf("blend: calls=%u pixels=%u time=%ums mutex=%ums wstr=%ums\n",
               ft_dc_calls, ft_dc_pixels, (unsigned)ft_dc_ticks,
               (unsigned)ft_mutex_ticks, (unsigned)ft_wstr_ticks);
    return 0;
}
MSH_CMD_EXPORT(fontstat, font cache statistics);
