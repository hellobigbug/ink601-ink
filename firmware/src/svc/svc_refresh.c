/* svc_refresh.c —— 分区残影预算与刷新决策（ADR-04）
 *
 * 全部是纯函数：G 表只在被调用时修改，决策函数不改状态。
 * 这样测试可以反复用同一个 G 表验证「决策顺序」而不会被记账干扰。
 */
#include "ink601/svc/ink_svc_refresh.h"

void ink_ghost_init(ink_ghost_t *g)
{
    if (g == NULL) {
        return;
    }
    ink_mem_set(g->g, 0, sizeof(g->g));
    g->pages_since_full = 0;
    g->g_full = INK_GHOST_G_FULL;
    g->g_mean = INK_GHOST_G_MEAN;
    g->n_full = INK_GHOST_N_FULL;
}

void ink_ghost_set_thresholds(ink_ghost_t *g, uint8_t g_full, uint8_t g_mean, uint16_t n_full)
{
    if (g == NULL) {
        return;
    }
    g->g_full = g_full;
    g->g_mean = g_mean;
    g->n_full = n_full;
}

uint8_t ink_ghost_k_temp_x10(int16_t temp_c)
{
    /* 低温残影加重：< 5 °C 时系数 ×1.5。
     * 物理原因是低温下墨水颗粒迁移变慢，同样的驱动波形留下的残余更多。 */
    return (temp_c < INK_GHOST_COLD_TEMP_C) ? INK_GHOST_K_TEMP_COLD_X10
                                            : INK_GHOST_K_TEMP_BASE_X10;
}

uint8_t ink_ghost_delta(uint8_t mean_abs_delta, uint8_t k_temp_x10)
{
    uint32_t v = (((uint32_t)mean_abs_delta * (uint32_t)k_temp_x10) + 5u) / 10u;

    if (v > 255u) {
        v = 255u;
    }
    return (uint8_t)v;
}

/* 把矩形换算成块区间，并裁剪到可视区。
 * 可视区 758×1024 → 95×128 块；块 95/96 列覆盖 760 px，最后一列只有 6 px 有效，
 * 但按整块记账更简单，且误差方向是「略微高估残影」，偏安全。 */
static void rect_to_blocks(const ink_rect_t *rect, int16_t *bx0, int16_t *bx1, int16_t *by0,
                           int16_t *by1)
{
    int32_t x0;
    int32_t y0;
    int32_t x1;
    int32_t y1;

    x0 = rect->x / INK_GHOST_BLOCK_PX;
    y0 = rect->y / INK_GHOST_BLOCK_PX;
    x1 = ((int32_t)rect->x + rect->w - 1) / INK_GHOST_BLOCK_PX;
    y1 = ((int32_t)rect->y + rect->h - 1) / INK_GHOST_BLOCK_PX;
    if (x0 < 0) {
        x0 = 0;
    }
    if (y0 < 0) {
        y0 = 0;
    }
    if (x1 > (INK_GHOST_COLS - 1)) {
        x1 = INK_GHOST_COLS - 1;
    }
    if (y1 > (INK_GHOST_ROWS - 1)) {
        y1 = INK_GHOST_ROWS - 1;
    }
    *bx0 = (int16_t)x0;
    *bx1 = (int16_t)x1;
    *by0 = (int16_t)y0;
    *by1 = (int16_t)y1;
}

void ink_ghost_accumulate(ink_ghost_t *g, const ink_rect_t *rect, const uint8_t *delta_map,
                          uint8_t k_temp_x10)
{
    int16_t bx0;
    int16_t bx1;
    int16_t by0;
    int16_t by1;
    int16_t bx;
    int16_t by;

    if ((g == NULL) || (delta_map == NULL) || ink_rect_is_empty(rect)) {
        return;
    }
    rect_to_blocks(rect, &bx0, &bx1, &by0, &by1);
    for (by = by0; by <= by1; ++by) {
        for (bx = bx0; bx <= bx1; ++bx) {
            uint32_t idx = ((uint32_t)by * (uint32_t)INK_GHOST_COLS) + (uint32_t)bx;
            uint32_t v = (uint32_t)g->g[idx] + (uint32_t)ink_ghost_delta(delta_map[idx],
                                                                         k_temp_x10);
            g->g[idx] = (v > 255u) ? 255u : (uint8_t)v;
        }
    }
}

void ink_ghost_accumulate_uniform(ink_ghost_t *g, const ink_rect_t *rect, uint8_t mean_abs_delta,
                                  uint8_t k_temp_x10)
{
    int16_t bx0;
    int16_t bx1;
    int16_t by0;
    int16_t by1;
    int16_t bx;
    int16_t by;
    uint8_t d;

    if ((g == NULL) || ink_rect_is_empty(rect)) {
        return;
    }
    rect_to_blocks(rect, &bx0, &bx1, &by0, &by1);
    d = ink_ghost_delta(mean_abs_delta, k_temp_x10);
    for (by = by0; by <= by1; ++by) {
        for (bx = bx0; bx <= bx1; ++bx) {
            uint32_t idx = ((uint32_t)by * (uint32_t)INK_GHOST_COLS) + (uint32_t)bx;
            uint32_t v = (uint32_t)g->g[idx] + (uint32_t)d;
            g->g[idx] = (v > 255u) ? 255u : (uint8_t)v;
        }
    }
}

void ink_ghost_reset_region(ink_ghost_t *g, const ink_rect_t *rect)
{
    int16_t bx0;
    int16_t bx1;
    int16_t by0;
    int16_t by1;
    int16_t bx;
    int16_t by;

    if ((g == NULL) || ink_rect_is_empty(rect)) {
        return;
    }
    rect_to_blocks(rect, &bx0, &bx1, &by0, &by1);
    for (by = by0; by <= by1; ++by) {
        for (bx = bx0; bx <= bx1; ++bx) {
            g->g[((uint32_t)by * (uint32_t)INK_GHOST_COLS) + (uint32_t)bx] = 0;
        }
    }
}

void ink_ghost_reset_all(ink_ghost_t *g)
{
    if (g == NULL) {
        return;
    }
    ink_mem_set(g->g, 0, sizeof(g->g));
}

void ink_ghost_note_page(ink_ghost_t *g)
{
    if (g == NULL) {
        return;
    }
    if (g->pages_since_full < 0xFFFFFFFFu) {
        g->pages_since_full++;
    }
}

void ink_ghost_note_full(ink_ghost_t *g)
{
    if (g == NULL) {
        return;
    }
    ink_mem_set(g->g, 0, sizeof(g->g));
    g->pages_since_full = 0;
}

uint8_t ink_ghost_dirty_max(const ink_ghost_t *g, const ink_rect_t *rect)
{
    int16_t bx0;
    int16_t bx1;
    int16_t by0;
    int16_t by1;
    int16_t bx;
    int16_t by;
    uint8_t mx = 0;

    if ((g == NULL) || ink_rect_is_empty(rect)) {
        return 0;
    }
    rect_to_blocks(rect, &bx0, &bx1, &by0, &by1);
    for (by = by0; by <= by1; ++by) {
        for (bx = bx0; bx <= bx1; ++bx) {
            uint8_t v = g->g[((uint32_t)by * (uint32_t)INK_GHOST_COLS) + (uint32_t)bx];
            if (v > mx) {
                mx = v;
            }
        }
    }
    return mx;
}

uint32_t ink_ghost_dirty_sum(const ink_ghost_t *g, const ink_rect_t *rect, uint32_t *out_blocks)
{
    int16_t bx0;
    int16_t bx1;
    int16_t by0;
    int16_t by1;
    int16_t bx;
    int16_t by;
    uint32_t sum = 0;
    uint32_t cnt = 0;

    if ((g == NULL) || ink_rect_is_empty(rect)) {
        if (out_blocks != NULL) {
            *out_blocks = 0;
        }
        return 0;
    }
    rect_to_blocks(rect, &bx0, &bx1, &by0, &by1);
    for (by = by0; by <= by1; ++by) {
        for (bx = bx0; bx <= bx1; ++bx) {
            sum += (uint32_t)g->g[((uint32_t)by * (uint32_t)INK_GHOST_COLS) + (uint32_t)bx];
            ++cnt;
        }
    }
    if (out_blocks != NULL) {
        *out_blocks = cnt;
    }
    return sum;
}

uint8_t ink_ghost_dirty_mean(const ink_ghost_t *g, const ink_rect_t *rect)
{
    uint32_t blocks = 0;
    uint32_t sum = ink_ghost_dirty_sum(g, rect, &blocks);

    if (blocks == 0u) {
        return 0;
    }
    if ((sum / blocks) > 255u) {
        return 255u;
    }
    return (uint8_t)(sum / blocks);
}

ink_refresh_mode_t ink_ghost_decide(const ink_ghost_t *g, const ink_rect_t *dirty,
                                    const ink_refresh_req_t *req)
{
    uint8_t g_full;
    uint8_t g_mean;
    uint16_t n_full;

    if (g == NULL) {
        return INK_REFRESH_PARTIAL;
    }
    g_full = (req != NULL) ? req->g_full : g->g_full;
    g_mean = (req != NULL) ? req->g_mean : g->g_mean;
    n_full = (req != NULL) ? req->n_full : g->n_full;

    /* 规则 1：反白/夜间、语言、字体族、唤醒首帧 —— 这些是「整屏语义变了」，
     * 局刷无法把旧图像从人眼记忆里抹掉，必须整屏全刷。 */
    if ((req != NULL) && (req->hints != 0u)) {
        return INK_REFRESH_FULL;
    }
    /* 规则 2/3：脏区残影超阈值 → 只对脏区做全刷，其余保持局刷。 */
    if (!ink_rect_is_empty(dirty)) {
        if (ink_ghost_dirty_max(g, dirty) >= g_full) {
            return INK_REFRESH_REGION_FULL;
        }
        if (ink_ghost_dirty_mean(g, dirty) >= g_mean) {
            return INK_REFRESH_REGION_FULL;
        }
    }
    /* 规则 4：页数兜底。即使残影分不高，长时间不整屏全刷也会累积偏色。 */
    if (g->pages_since_full >= (uint32_t)n_full) {
        return INK_REFRESH_FULL;
    }
    return INK_REFRESH_PARTIAL;
}

ink_refresh_mode_t ink_ghost_apply(ink_ghost_t *g, const ink_rect_t *dirty,
                                   const ink_refresh_req_t *req)
{
    ink_refresh_mode_t mode;

    if (g == NULL) {
        return INK_REFRESH_PARTIAL;
    }
    mode = ink_ghost_decide(g, dirty, req);
    switch (mode) {
    case INK_REFRESH_FULL:
        ink_ghost_note_full(g);
        break;
    case INK_REFRESH_REGION_FULL:
        ink_ghost_reset_region(g, dirty);
        break;
    case INK_REFRESH_PARTIAL:
    default:
        /* 局刷后的残影累加由调用方在送显完成后做（需要真实的灰度变化量）。 */
        break;
    }
    return mode;
}

/* ================= ADR-21 ================= */

ink_refresh_intensity_t ink_refresh_intensity_of(ink_refresh_kind_t kind)
{
    /* 强区四类：封面、书架材质、图片、**正文文字区**。
     * 前三类的共同点是「有大面积中间灰」，柔和差分会留下上一帧的灰阶轮廓。
     * 正文归强的理由不同：文字成像质量优先 —— 连续翻页后柔和差分会把上一页的
     * 字缘灰留在新页上，表现为「字看起来发虚」。ADR-21 的清单里正文两边都没列，
     * 这里按「成像质量优先」裁定归强。
     *
     * ⚠️ 归强 ≠ 全刷：强度只决定灰阶整理程度，翻页仍然走局刷波形（表 B）。
     * 「强」不会把一次翻页变成黑闪 —— 全刷由 ADR-04 的残影预算决定，与本函数无关。
     * 其余（状态栏 / 题头 / 分页栏 / 设置列表）是「白底 + 少量墨」，
     * 柔和模式只把留白往白擦，残影方向是往白收敛，安全。 */
    switch (kind) {
    case INK_REFRESH_KIND_COVER:
    case INK_REFRESH_KIND_SHELF_MATERIAL:
    case INK_REFRESH_KIND_IMAGE:
    case INK_REFRESH_KIND_BODY_TEXT:
        return INK_REFRESH_INTENSITY_STRONG;
    case INK_REFRESH_KIND_STATUS_BAR:
    case INK_REFRESH_KIND_HEADER:
    case INK_REFRESH_KIND_PAGER:
    case INK_REFRESH_KIND_SETTINGS_LIST:
    case INK_REFRESH_KIND_COUNT:
    default:
        return INK_REFRESH_INTENSITY_SOFT;
    }
}

void ink_refresh_plan_init(ink_refresh_plan_t *p)
{
    if (p == NULL) {
        return;
    }
    ink_mem_set(p, 0, sizeof(*p));
    p->union_rect = ink_rect_make(0, 0, 0, 0); /* 空矩形 = 没有可送显区域 */
}

ink_err_t ink_refresh_plan_add(ink_refresh_plan_t *plan, const ink_rect_t *rect,
                               ink_refresh_kind_t kind)
{
    if ((plan == NULL) || ink_rect_is_empty(rect)) {
        return INK_ERR_ARG;
    }
    if (plan->count >= INK_REFRESH_PLAN_MAX) {
        return INK_ERR_OVERFLOW;
    }
    plan->zones[plan->count].rect = *rect;
    plan->zones[plan->count].kind = kind;
    plan->zones[plan->count].intensity = ink_refresh_intensity_of(kind);
    plan->count++;
    /* 并集在这里增量维护：调用方拿 plan->union_rect 就能一次送显，
     * 不需要再遍历 zones[]（遍历一次就多一次「忘了更新并集」的机会）。 */
    plan->union_rect = ink_rect_union(&plan->union_rect, rect);
    return INK_OK;
}

ink_err_t ink_refresh_plan_build(ink_refresh_plan_t *plan, const ink_rect_t *dirty,
                                 ink_refresh_kind_t kind)
{
    if (plan == NULL) {
        return INK_ERR_ARG;
    }
    ink_refresh_plan_init(plan);
    if (ink_rect_is_empty(dirty)) {
        return INK_ERR_EMPTY; /* 没有脏区就没有计划：调用方该跳过这一轮刷新 */
    }
    /* 分类规则集中在 ink_refresh_intensity_of()，正文文字区在那里归 STRONG。 */
    return ink_refresh_plan_add(plan, dirty, kind);
}

ink_rect_t ink_refresh_plan_bounds(const ink_refresh_plan_t *plan)
{
    if (plan == NULL) {
        return ink_rect_make(0, 0, 0, 0);
    }
    return plan->union_rect;
}

bool ink_refresh_plan_has_strong(const ink_refresh_plan_t *plan)
{
    uint8_t i;

    if (plan == NULL) {
        return false;
    }
    for (i = 0u; i < plan->count; ++i) {
        if (plan->zones[i].intensity == INK_REFRESH_INTENSITY_STRONG) {
            return true;
        }
    }
    return false;
}

uint8_t ink_refresh_plan_commit_count(const ink_refresh_plan_t *plan)
{
    /* 恒为 1，而且必须是 1。
     *
     * 硬件侧的事实：ink_epd_send() / ink_hal_lcdc_send() 都是**单矩形**接口，
     * LCDC 一次只写一组 x/y/w/h。所以「同轮扫描同步」在实现上只有一种做法：
     * 取强柔区的**并集矩形**（plan->union_rect），一次提交、一次扫描。
     * 拆成多次提交就是 ADR-21 明确要消灭的「强区先出来、柔和区后出来」。
     *
     * 参数留着是为了让调用方在 review 时能一眼看到这条约束被断言过。 */
    INK_UNUSED(plan);
    return 1u;
}

/* ---- 手动全刷请求 ---- */

static bool s_manual_full_pending;
static uint32_t s_manual_full_count;

void ink_refresh_manual_full(void)
{
    s_manual_full_pending = true;
    s_manual_full_count++;
}

bool ink_refresh_manual_full_take(void)
{
    bool was = s_manual_full_pending;

    s_manual_full_pending = false;
    return was;
}

uint32_t ink_refresh_manual_full_count(void)
{
    return s_manual_full_count;
}

void ink_refresh_manual_full_reset(void)
{
    s_manual_full_pending = false;
    s_manual_full_count = 0u;
}
